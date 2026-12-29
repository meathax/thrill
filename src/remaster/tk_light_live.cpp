#include "tk_light_live.h"
#include "tk_effects_live.h"
#include "tk_frame_tag.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace {
struct Shared { std::mutex mu; tktag::Recent<tklight::LightFrame> frames{true}; };
Shared &shared() { static Shared s; return s; }
std::atomic<int> g_wanted{0};
} // namespace

namespace tklight {
std::shared_ptr<const LightFrame> light_frame(uint32_t flip) {
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    return s.frames.get(flip);
}
} // namespace tklight
extern "C" int tk_light_live_wanted(void) { return g_wanted.load(std::memory_order_relaxed); }
extern "C" void tk_light_live_set_wanted(int on) {
    g_wanted.store(on != 0);        /* the frames go at the next flip: while the game stands still, on again means the same picture again */
}

#if defined(PSX_HAS_GAME_DISPATCH)
#include "tk_guest_mesh.h"
#include "tk_light_scene.h"
#include "../title/tk_timeline.h"
#include "mod_plugins.h"

namespace {
using namespace tklight;
using namespace tkguest;
struct Live {
    std::shared_ptr<const Mesh> arena, skin[kSlots];
    uint64_t arena_key = 0, skin_key[kSlots] = {}, serial = 0;
    uint32_t mesh_serial = 0;
    struct Past {
        bool drew = false, seen = false; int32_t ended = 0; V3 at{0, 0, 0};
        uint64_t light_key = 0; uint16_t light_n[2] = {}; uint32_t light_at[2][128] = {}; float light_most[2][128] = {};
    } past;      /* seen: the moment of the kill move, when it ended and where it was */
};
Live &live() { static Live l; return l; }
Live::Past keep_past() { return live().past; }
void back_past(const Live::Past &p) { live().past = p; }
const tktime::Add<keep_past, back_past> g_kept("light", [] { live().past = {}; });

uint64_t mix(uint64_t k, uint64_t v) { return (k ^ v) * 1099511628211ull; }
/* Texture words of a part: moving water and lit panels rewrite them in place. */
uint64_t part_key(uint32_t part, uint64_t k) {
    const int blocks = rs16(part);
    const uint32_t list = rd32(part + 4);
    if (blocks <= 0 || blocks > 4 || !ram(list, (uint32_t)blocks * 4)) return k;
    for (int b = 0; b < blocks; ++b) {
        const uint32_t base = rd32(list + (uint32_t)b * 4);
        if (!ram(base, 4)) return k;
        const uint32_t head = rd32(base), n = head & 0xFFFFu, type = (head >> 16) & 15u, stride = type == 0 ? 0x4Cu : type == 2 ? 0x5Cu : 0u;
        k = mix(k, head);
        if (!stride || n > 2048 || !ram(base, n * stride)) continue;
        for (uint32_t i = 0; i < n; ++i) k = mix(k, ((uint64_t)rd32(base + i * stride + 16) << 32) | rd32(base + i * stride + (type ? 28 : 24)));
    }
    return k;
}
/* The game turns the arena down by darkening the colours in its ready-made polygons.
 * How bright it is: what a sample of them has now over the most it had. */
float arena_light() {
    auto &g = live().past;
    const uint32_t parts = rd32(TKG_MODELS + 0x10);
    const int count = rs32(TKG_MODELS + 4);
    if (!ram(parts, 0x44) || count <= 0 || count > 50 || !ram(parts, (uint32_t)count * 0x44)) { g.light_key = 0; return 1.f; }
    uint64_t key = mix(mix(1469598103934665603ull, parts), ((uint64_t)(uint32_t)rs32(TKG_STAGE) << 8) | (uint32_t)count);
    for (int p = 0; p < count; ++p) key = mix(key, rd32(parts + (uint32_t)p * 0x44 + 4));
    if (key != g.light_key) {
        g.light_key = key;
        std::vector<uint32_t> all[2];
        for (int p = 0; p < count; ++p) {
            const uint32_t part = parts + (uint32_t)p * 0x44, list = rd32(part + 4);
            const int blocks = rs16(part);
            if (blocks <= 0 || blocks > 4 || !ram(list, (uint32_t)blocks * 4)) continue;
            for (int b = 0; b < blocks; ++b) {
                const uint32_t base = rd32(list + (uint32_t)b * 4);
                if (!ram(base, 4)) break;
                const uint32_t head = rd32(base), n = head & 0xFFFFu, type = (head >> 16) & 15u, stride = type == 0 ? 0x4Cu : type == 2 ? 0x5Cu : 0u;
                if (!stride || n > 2048 || !ram(base, n * stride)) continue;
                for (uint32_t i = 0; i < n; ++i) for (uint32_t c = 0; c < 2; ++c) all[c].push_back(base + i * stride + 8u + c * (type ? 0x28u : 0x20u));
            }
        }
        for (int c = 0; c < 2; ++c) {
            const size_t step = all[c].size() / 128 + 1;
            uint16_t k = 0;
            for (size_t i = 0; i < all[c].size() && k < 128; i += step) if (!(rd32(all[c][i]) & 0x01000000u)) { g.light_at[c][k] = all[c][i]; g.light_most[c][k] = 0.f; ++k; }      /* not the ones that ignore their colour */
            g.light_n[c] = k;
        }
    }
    const int c = rs32(TKG_DB_INDEX) & 1;
    float is = 0, most = 0;
    for (uint16_t i = 0; i < g.light_n[c]; ++i) {
        const uint32_t w = rd32(g.light_at[c][i]);
        const float v = (float)((w & 255u) + (w >> 8 & 255u) + (w >> 16 & 255u));
        g.light_most[c][i] = std::max(g.light_most[c][i], v);
        is += v; most += g.light_most[c][i];
    }
    return most > 0 && is < .96f * most ? is / most : 1.f;
}
void append(Mesh &m, const std::vector<LTri> &lt, int part, const Pose *pose) {
    for (const LTri &t : lt) {
        for (int k = 0; k < 3; ++k) m.verts.push_back({pose ? apply(*pose, t.v[k]) : t.v[k], (float)t.uv[k][0], (float)t.uv[k][1], {t.rgb[k][0], t.rgb[k][1], t.rgb[k][2], 255}});
        m.tris.push_back({t.tpage, t.clut, (uint8_t)part, t.textured, t.semi, 0});
    }
}
void build_arena(Live &g) {
    const uint32_t skel = rd32(TKG_MODELS), parts = rd32(TKG_MODELS + 0x10);
    const int count = rs32(TKG_MODELS + 4);
    if (!ram(skel, 16) || !ram(parts, 0x44) || count <= 0 || count > 50) { g.arena.reset(); g.arena_key = 0; return; }
    uint64_t key = mix(mix(1469598103934665603ull, skel), parts ^ ((uint64_t)(uint32_t)rs32(TKG_STAGE) << 32));
    Mat m[50];
    bool ok[50];
    for (int p = 0; p < count; ++p) {
        ok[p] = coord_world(rd32(skel + (uint32_t)p * 16 + 4), m[p]);
        if (!ok[p]) continue;
        for (const double v : m[p].m) key = mix(key, (uint64_t)(int64_t)(v * 4096));
        for (const double v : m[p].t) key = mix(key, (uint64_t)(int64_t)v);
        key = part_key(parts + (uint32_t)p * 0x44, key);
    }
    if (key == g.arena_key) return;
    auto mesh = std::make_shared<Mesh>();
    for (int p = 0; p < count; ++p) {
        std::vector<LTri> lt;
        if (!ok[p] || !read_part(parts + (uint32_t)p * 0x44, lt)) continue;
        const Pose q = to_pose(m[p]);
        append(*mesh, lt, p, &q);
    }
    /* The upright cards a torch's fire is painted on are light, not boards: rays pass, and the
     * renderer burns them itself. Their picture changes every few frames, so go by the place:
     * they stand on the burner, unlike the wall of the niche behind them. */
    const Rig &rig = rig_for(rs32(TKG_STAGE));
    for (size_t i = 0; i < mesh->tris.size(); ++i) {
        const MeshVert *v = &mesh->verts[i * 3];
        const float top = std::max(v[0].p.y, std::max(v[1].p.y, v[2].p.y)), foot = std::min(v[0].p.y, std::min(v[1].p.y, v[2].p.y));
        if (top - foot < .8f) continue;
        for (int l = 0; l < rig.count && rig.lights[l].flicker == Flicker::Flame; ++l) {
            const float at = foot - rig.lights[l].pos.y;
            bool all = at > -.60f && at < -.20f;
            for (int k = 0; k < 3; ++k) { const V3 d = v[k].p - rig.lights[l].pos; all = all && d.x * d.x + d.z * d.z < .22f; }
            if (all) { mesh->tris[i].semi = 1; break; }
        }
    }
    mesh->serial = ++g.mesh_serial; mesh->parts = count;
    g.arena_key = key;
    g.arena = mesh->tris.empty() ? nullptr : mesh;
    /* TK_LIGHT_DUMP=dir, test runs only: where the lamps of an arena are. */
    if (const char *d = std::getenv("TK_LIGHT_DUMP"); d && *d) {
        char name[512];
        std::snprintf(name, sizeof name, "%s/arena_%d.txt", d, rs32(TKG_STAGE));
        if (FILE *f = std::fopen(name, "w")) {
            for (size_t i = 0; i < mesh->tris.size(); ++i) {
                const MeshTri &t = mesh->tris[i];
                std::fprintf(f, "%d %d %d %04x %04x", t.part, t.textured, t.semi, t.tpage, t.clut);
                for (int k = 0; k < 3; ++k) { const MeshVert &v = mesh->verts[i * 3 + (size_t)k]; std::fprintf(f, " %.3f %.3f %.3f %d %d %d %d %d", v.p.x, v.p.y, v.p.z, (int)v.u, (int)v.v, v.rgb[0], v.rgb[1], v.rgb[2]); }
                std::fputc('\n', f);
            }
            std::fclose(f);
        }
    }
}
void build_actor(Live &g, int s, Actor &a) {
    const uint32_t f = fighter(s);
    const int who = rs16(f + TKG_F_CHAR), model = rs16(f + TKG_F_MODEL);
    if (who < 0 || who > 10 || model < 1 || model > 4) { g.skin_key[s] = 0; return; }
    const uint32_t m = TKG_MODELS + (uint32_t)model * TKG_MODEL_STRIDE, skel = rd32(m), parts = rd32(m + 0x10);
    const int count = std::min(rs32(m + 4), kParts);
    if (!ram(skel, 16) || !ram(parts, 0x44) || count <= 0) return;
    uint64_t key = mix(mix(1469598103934665603ull, skel), parts ^ ((uint64_t)(who * 64 + count) << 32));
    for (int p = 0; p < count; ++p) key = part_key(parts + (uint32_t)p * 0x44, key);
    if (key != g.skin_key[s] || !g.skin[s]) {
        auto mesh = std::make_shared<Mesh>();
        for (int p = 0; p < count; ++p) {
            std::vector<LTri> lt;
            if (read_part(parts + (uint32_t)p * 0x44, lt)) append(*mesh, lt, p, nullptr);
            if (who != 4 || count != 17 || p < 15) continue;           /* Marukka's wings: which of the 13 corners each corner is */
            mesh->soft.resize((mesh->verts.size() - lt.size() * 3), 255);
            const uint32_t from = rd32(parts + (uint32_t)p * 0x44 + 0xC);
            for (const LTri &t : lt) for (uint32_t k = 0; k < 3; ++k) {
                const uint32_t at = rd32(t.rec + (t.type == 6 ? 0x3Cu : t.type == 0 ? 0x44u : 0x54u) + k * 4), i = (at >= 0x1F800000u && at < 0x1F800400u ? at - 0x1F800000u : at - from) / 8;
                mesh->soft.push_back(i < 13 ? (uint8_t)((p - 15) * 13 + (int)i) : (uint8_t)255);
            }
        }
        mesh->serial = ++g.mesh_serial; mesh->parts = count;
        mesh->who = who; mesh->costume = rs16(f + TKG_F_COSTUME);
        for (int p = 1; p < count; ++p) {                    /* up the joints to the first one that carries a part */
            uint32_t at = rd32(skel + (uint32_t)p * 16 + 4);
            for (int d = 0; d < 24 && ram(at, 0x50) && mesh->up[(size_t)p] < 0 && (at = rd32(at + TKG_COORD_SUPER)) != 0; ++d)
                for (int q = 0; q < count; ++q) if (q != p && rd32(skel + (uint32_t)q * 16 + 4) == at) { mesh->up[(size_t)p] = (int8_t)q; break; }
        }
        g.skin[s] = mesh; g.skin_key[s] = key;
    }
    for (int p = 0; p < count; ++p) {
        Mat w;
        if (coord_world(rd32(skel + (uint32_t)p * 16 + 4), w)) a.pose[p] = to_pose(w);
    }
    a.bent = who == 4 && count == 17;
    for (uint32_t w = 0; w < 2 && a.bent; ++w) {
        const uint32_t part = parts + (15 + w) * 0x44, at = rd32(part + 0xC);
        if (rd32(part + 0x10) != 13 || !ram(at, 13 * 8)) { a.bent = false; break; }
        for (uint32_t i = 0; i < 13; ++i) a.bend[w * 13 + i] = world(rs16(at + i * 8), rs16(at + i * 8 + 2), rs16(at + i * 8 + 4));
    }
    a.mesh = g.skin[s];
    a.hidden = rd32(m + 0x2B8);
    a.live = drawn(f) && !a.mesh->tris.empty();
}
/* The game's own test for the moment is that of 0x80022C3C: a killer, the byte still 0, and no word at 0x8009F698. */
void rite(Live &g, LightFrame &f) {
    Live::Past &was = g.past; Rite &o = f.rite;
    const int slot = rs32(TKG_FIN_KILLER), tick = rs32(TKG_FIN_TICK);
    if (rs32(TKG_FIN_ACTIVE) != 1 || slot < 0 || slot >= kSlots) { was.seen = false; return; }
    const bool over = psx_mod_read_byte(TKG_FIN_OVER) != 0, kills = psx_mod_read_byte(TKG_FIN_KILLS) != 0;
    const int left = rs32(TKG_FIN_SHORT_LEFT);
    o.brief = rs32(TKG_FIN_BRIEF) != 0;      /* more than two are left: a short kill, with a moment of its own */
    o.slot = (int8_t)slot; o.tick = (int16_t)std::clamp(tick, 0, 30000);
    if (o.brief && !kills) {
        o.is = left > 0 ? Rite::Earning : Rite::Armed; o.tick = (int16_t)std::clamp(150 - left, 0, 150);
        if (left > 0 || !was.seen) { if (const Actor &a = f.actor[slot]; a.mesh) was.at = {a.pose[0].t.x, 0, a.pose[0].t.z}; was.ended = f.tick; was.seen = true; }
        o.since = (int16_t)std::clamp(f.tick - was.ended, 0, 30000);
    } else if (!over && !kills) {
        o.is = Rite::Earning;
        if (const Actor &a = f.actor[slot]; a.mesh && (tick < 0x30 || !was.seen)) {      /* he is put in his place first */
            V3 s{0, 0, 0}; int n = 0; for (int p = 0; p < a.mesh->parts && p < kParts; ++p) if (!(a.hidden >> p & 1u)) { s = s + a.pose[p].t; ++n; }
            if (n) was.at = {s.x / (float)n, 0, s.z / (float)n};
        }
        was.seen = true; was.ended = f.tick;
    } else if (kills || !tick) {
        o.is = kills ? Rite::Killing : Rite::Armed;
        if (kills && o.brief && (rs32(TKG_FIN_BEGUN) & 255)) {
            o.move_id = int16_t(200 + (rs32(TKG_FIN_BRIEF_KIND) & 3));
            o.move_frame = o.tick;
        } else if (kills && !o.brief && rs32(fighter(slot) + TKG_F_MOVE) == 9) {
            o.move_id = int16_t(rs32(TKG_FIN_MOVE));
            o.move_frame = int16_t(rs32(fighter(slot) + TKG_F_ANIM_FRAME));
        }
        o.since = (int16_t)(was.seen ? std::clamp(f.tick - was.ended, 0, 30000) : 30000);
    }
    o.at = was.at;
}
} // namespace

extern "C" void tk_frame_on_flip(void) {
    const int page = rs32(TKG_DB_INDEX) & 1;
    if (rs32(TKG_PAUSED)) { tk_frame_flip_over(); return; }        /* box and words go over the standing picture */
    tk_frame_flip(page); tk_frame_set_light(arena_light());
}
extern "C" void tk_light_live_on_mesh_master(uint32_t model) { if (model == 0) live().past.drew = true; }
extern "C" void tk_light_live_on_flip(void) {
    tk_effects_live_on_flip();
    Live &g = live();
    const bool traced = g_wanted.load(std::memory_order_relaxed) != 0;
    if (!traced) { g.past.drew = false; Shared &s = shared(); std::lock_guard<std::mutex> l(s.mu); s.frames.clear(); return; }
    std::shared_ptr<LightFrame> f;
    Mat v;
    if (g.past.drew) build_arena(g);
    if (g.past.drew && g.arena && read_matrix(TKG_CAMERA_VIEW, v)) {
        f = std::make_shared<LightFrame>();
        f->serial = ++g.serial; f->flip = tk_frame_now(); f->tick = rs32(TKG_COMBAT_TICK); f->page = rs32(TKG_DB_INDEX) & 1; f->stage = rs32(TKG_STAGE);
        static const float flip[3] = {1, -1, -1};
        for (int r = 0; r < 3; ++r) { for (int c = 0; c < 3; ++c) f->view[r * 3 + c] = (float)v.m[r * 3 + c] * flip[c]; f->view_t[r] = (float)v.t[r] / kUnitsPerMetre; }
        const int h = rs32(TKG_PROJ_H);
        f->h = h > 50 && h < 4000 ? (float)h : 450.f;
        f->arena = g.arena;
        for (uint32_t p = 0; p < 50; ++p) f->arena_hidden |= (uint64_t)(psx_mod_read_byte(TKG_SET_HIDDEN + p) != 0) << p;
        for (int s = 0; s < kSlots; ++s) build_actor(g, s, f->actor[s]);
        rite(g, *f);
    }
    g.past.drew = false;
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    s.frames.put(tk_frame_now(), f);
}
#else
extern "C" void tk_frame_on_flip(void) {}
extern "C" void tk_light_live_on_mesh_master(uint32_t) {}
extern "C" void tk_light_live_on_flip(void) {}
#endif
