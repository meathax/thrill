#include "tk_pose_blend.h"
#include "tk_gore_play.h"
#include "tk_arena_atmosphere.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <utility>

namespace tkgore {

/* --- tape ------------------------------------------------------------------ */
void Tape::back_to(uint64_t serial) {
    if (serial > next_) return;
    while (!notes_.empty() && notes_.back().serial >= serial) { notes_.pop_back(); ++torn_; }
    next_ = serial;
}
void Tape::cut_after(uint32_t tick) {
    while (!notes_.empty() && (int32_t)(notes_.back().tick - tick) > 0) { notes_.pop_back(); ++torn_; }
    next_ = notes_.empty() ? played_ + 1 : notes_.back().serial + 1;
}
void Tape::clear() { notes_.clear(); next_ = played_ + 1; }

/* --- rounds and switches ---------------------------------------------------- */
void Play::saying(const char *ev, const char *fmt, ...) {
    if (!host_.saying()) return;
    char text[1200];
    va_list ap; va_start(ap, fmt); std::vsnprintf(text, sizeof text, fmt, ap); va_end(ap);
    host_.say(ev, now_, text);
}
/* `keep`: the same match goes on in the same arena, over what the last round left there. */
void Play::new_round(const char *why, int mode, int stage, uint64_t cycles, bool keep) {
    dir_->begin_round(keep, now_);
    rounds_ += keep;
    forget_pending();
    std::memset(owned_, 0, sizeof owned_);
    round_cycle_ = cycles; native_tick_ = -1000;
    host_.drop_frames();
    host_.hush();
    round_tick_ = sim_tick_ = now_;
    contact_pose_tick_ = -1;
    overlay_ok_ = false;
    for (int s = 0; s < kSlots; ++s) { skin_key_[s] = 0; hit_tick_[s] = -1000; }
    host_.begun();
    cut_of_ = gore_id_ = -1; scripted_ = false; gore_late_ = 7;
    std::memset(hidden_, 0, sizeof hidden_);
    saying("round", ",\"epoch\":%llu,\"why\":\"%s\",\"mode\":%d,\"stage\":%d,\"kept\":%zu", (unsigned long long)dir_->round_epoch(), why, mode, stage, dir_->sim().paint_log().size());
}
void Play::restart() {
    /* The renderer knows marks by epoch: it must never see one twice. */
    if (dir_) epoch_base_ += dir_->sim().epoch() + 1;
    dir_.reset();
    host_.drop_frames(); host_.hush();
    forget_pending();
    std::memset(owned_, 0, sizeof owned_);
    arena_.reset(); arena_key_ = 0; arena_stage_ = -1; arena_tris_.clear();
    for (int s = 0; s < kSlots; ++s) { skin_key_[s] = 0; skin_[s].reset(); present_[s] = false; hit_tick_[s] = -1000; hit_move_[s] = hit_index_[s] = 0; burn_[s] = 0; burn_of_[s] = 0; for (int l = 0; l < kLimbs; ++l) limb_[s][l] = limb_prev_[s][l] = V3{}; }
    limb_tick_ = -1000; contact_pose_tick_ = -1; touch_tick_ = fin_logged_ = cut_of_ = gore_id_ = -1; scripted_ = false; fin_from_ = 0; rounds_ = 0;
    std::memset(hidden_, 0, sizeof hidden_);
    was_active_ = was_shown_ = have_round_ = overlay_ok_ = false;
    sim_tick_ = -1; round_tick_ = 0; round_cycle_ = 0; events_ = 0; blood_ = -1;
    host_.blood(-1);
}

/* Before anything of a scene is played; true = effects are live now. */
bool Play::sync(const Scene &sc) {
    if (!dir_) {
        if (!on()) return false;
        dir_.reset(new Director());
        std::string err;
        data_ok_ = dir_->profiles().load_embedded(&err);
        host_.made(data_ok_, err);
        have_round_ = false;
    }
    const TkBloodSetting blood = sc.blood == 1 ? TK_BLOOD_ON : sc.blood == 0 ? TK_BLOOD_OFF : TK_BLOOD_UNPROVEN;
    blood_ = sc.blood == 1 ? 1 : sc.blood == 0 ? 0 : -1;
    host_.blood(blood_);
    if (sc.reset) { new_round("session reset", sc.mode, sc.stage, sc.cycles); arena_key_ = 0; }
    /* The combat clock only runs forward inside a round. A step back, or a leap,
     * is a restored state, whether or not the host announced it. */
    const int32_t t = now_;
    const bool leapt = have_round_ && was_shown_ && sim_tick_ >= 0 && (t < sim_tick_ || t > sim_tick_ + 300);
    if (sc.restored || leapt) {
        contact_pose_tick_ = -1;
        forget_pending();
        /* Every round has the same ticks; the machine's own clock tells them apart. */
        if (have_round_ && sc.cycles >= round_cycle_ && t >= round_tick_ && t <= sim_tick_) {
            std::memset(owned_, 1, sizeof owned_);          /* its stock blood was all replaced */
            dir_->rewind(t);
            for (int s = 0; s < kSlots; ++s) if (burn_[s] > 0)
                burn_[s] = std::clamp(float(t - burn_from_[s] + 1) / 75.f, 0.f, burn_[s]);
            sim_tick_ = t; cut_of_ = gore_id_ = -1; scripted_ = false; gore_late_ = 0; saying("restore", ",\"to\":%d,\"marks\":%zu", t, dir_->sim().paint_log().size()); }
        else new_round("restored another round", sc.mode, sc.stage, sc.cycles);
        host_.drop_frames();
        host_.hush();
    }
    if (dir_->set_blood(blood)) { forget_pending(); std::memset(owned_, 0, sizeof owned_); host_.drop_frames(); host_.hush(); saying("blood", ",\"gate\":%d", sc.blood); host_.books(); }
    if (!match_ && !ultra_) {
        if (was_active_ || was_shown_) { new_round("Original selected", sc.mode, sc.stage, sc.cycles); host_.books(); }
        was_active_ = was_shown_ = false;
        return false;
    }
    if (!match_ && !shown_) {
        if (was_shown_) { dir_->sim().expire_airborne(); forget_pending(); host_.drop_frames(); host_.hush(); saying("hidden", "%s", ""); }
        was_shown_ = false;
        was_active_ = true;
        return false;
    }
    if (!was_shown_) sim_tick_ = t;
    was_active_ = was_shown_ = true;
    return blood == TK_BLOOD_ON && data_ok_;
}

/* --- geometry --------------------------------------------------------------- */
void Play::build_arena(const SetShape &set) {
    if (set.key == arena_key_) return;
    /* Read anew for the next round, it is still the same room: nothing in it has to go. */
    const auto same = [](const V3 &a, const V3 &b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    if (arena_ && arena_key_ && set.stage == arena_stage_ && std::equal(set.tris.begin(), set.tris.end(), arena_tris_.begin(), arena_tris_.end(), [&](const InTri &a, const InTri &b) { return same(a.a, b.a) && same(a.b, b.b) && same(a.c, b.c) && a.open == b.open && a.part == b.part; })) { arena_key_ = set.key; return; }
    arena_stage_ = set.stage; arena_tris_ = set.tris;
    std::vector<InTri> tris = set.tris;
    /* The cage's set also holds the red card, 50 m wide and 3 m under the floor, and eight more cages far off: the game's picture of the outside.
     * No blood belongs there, and with them the atlas left a metre of its floor 54 pixels where the others have 155 to 262. */
    tris.erase(std::remove_if(tris.begin(), tris.end(), [](const InTri &t) {
        const auto away = [](const V3 &p) { return p.x * p.x + p.z * p.z > 144.f; };
        return std::max({t.a.y, t.b.y, t.c.y}) < -2.f || (away(t.a) && away(t.b) && away(t.c));
    }), tris.end());
    for (InTri &t : tris) t.mat = dir_->profiles().receiver(set.stage, normalize(cross(t.b - t.a, t.c - t.a)), (t.a + t.b + t.c) * (1.f / 3));
    /* A grate lets blood through its openings and holds no pool. The sewer's floor is listed as one too, but it is laid in stone without an opening
     * (the cage's has twelve): blood crept over twice the ground there, a tenth of a millimetre thick, and looked like paint. */
    if (std::none_of(tris.begin(), tris.end(), [](const InTri &t) { return t.mat == Material::Grate && t.open; }))
        for (InTri &t : tris) if (t.mat == Material::Grate) t.mat = Material::Stone;
    arena_key_ = set.key;
    dir_->sim().set_arena(tris);
    const Sim &sim = dir_->sim();
    auto mesh = std::make_shared<ArenaMesh>();
    mesh->serial = arena_serial_++;
    mesh->stage = set.stage;
    const auto &charts = sim.charts();
    std::vector<int> order(charts.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = (int)i;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return charts[a].gh > charts[b].gh; });
    mesh->film_x.assign(charts.size(), -1); mesh->film_y.assign(charts.size(), -1);
    int x = 0, y = 0, shelf = 0;
    for (int i : order) {
        const Chart &c = charts[i];
        if (c.gw + 4 > 1024) continue;                 /* two cells of nothing round each: the shader looks over four by four */
        if (x + c.gw + 4 > 1024) { x = 0; y += shelf; shelf = 0; }
        if (y + c.gh + 4 > 1024) break;
        mesh->film_x[i] = x + 2; mesh->film_y[i] = y + 2;
        x += c.gw + 4; shelf = std::max(shelf, c.gh + 4);
    }
    mesh->film_w = mesh->film_h = 1024;
    for (const RTri &t : sim.tris()) {
        const Chart &c = charts[(size_t)t.chart];
        for (const V3 &p : {t.a, t.b, t.c}) {
            const V3 d = p - c.o;
            const float s = dot(d, c.u), v = dot(d, c.v);
            ArenaVert a;
            a.p[0] = p.x; a.p[1] = p.y; a.p[2] = p.z;
            a.n[0] = c.n.x; a.n[1] = c.n.y; a.n[2] = c.n.z;
            a.atlas[0] = c.ax + s * c.ascale; a.atlas[1] = c.ay + v * c.ascale;
            a.film[0] = mesh->film_x[(size_t)t.chart] < 0 ? -1.f : (float)mesh->film_x[(size_t)t.chart] + s / c.cell;
            a.film[1] = (float)mesh->film_y[(size_t)t.chart] + v / c.cell;
            a.mat = (float)c.mat; a.open = t.open ? 1.f : 0.f; a.part = (float)t.part;
            mesh->verts.push_back(a);
        }
        mesh->atlas_scale = c.ascale;
    }
    for (const Chart &c : charts) { Chart p; p.n = c.n; p.u = c.u; p.v = c.v; p.o = c.o; p.w = c.w; p.h = c.h; p.mat = c.mat; p.cell = c.cell; p.gw = c.gw; p.gh = c.gh; p.ax = c.ax; p.ay = c.ay; p.ascale = c.ascale; p.gu = c.gu; p.gv = c.gv; mesh->charts.push_back(p); }
    arena_ = mesh;
    saying("arena", ",\"stage\":%d,\"parts\":%d,\"tris\":%zu,\"bars\":%zu,\"charts\":%zu,\"atlas_px_per_m\":%.1f,\"flip\":%d", set.stage, set.parts, tris.size(), (size_t)std::count_if(sim.tris().begin(), sim.tris().end(), [](const RTri &t) { return t.open; }), charts.size(), mesh->atlas_scale, set.turned);
}
void Play::build_fighter(const Scene &sc, int s) {
    const Scene::Body &b = sc.body[s];
    present_[s] = false;
    if (b.state == Scene::Body::Nobody && skin_key_[s]) { dir_->sim().clear_fighter(s); skin_key_[s] = 0; }
    if (b.state != Scene::Body::Here || !b.skin) return;
    dir_->set_actor(s, b.who, b.costume);
    if (b.key != skin_key_[s] || !skin_[s]) {
        skin_key_[s] = b.key;
        saying("actor", ",\"slot\":%d,\"char\":%d,\"costume\":%d,\"model\":%d,\"parts\":%d,\"tris\":%zu,\"gen\":%u", s, b.who, b.costume, b.model, b.skin->parts, b.skin->verts.size() / 3, dir_->actor_generation(s));
    }
    skin_[s] = b.skin;
    dir_->sim().set_fighter(s, dir_->actor_generation(s), b.skin->shape, b.skin->parts);
    present_[s] = true;
}
/* Victim surface: the part of the struck region that is closest to the contact. */
int Play::struck_part(const Scene &sc, int s, int region, V3 at) const {
    static const int head[] = {14}, body[] = {7, 0, 8, 11}, legs[] = {1, 2, 3, 4, 5, 6, 0};
    const int *set = region == 0xE ? head : region == 2 ? legs : body;
    const int n = region == 0xE ? 1 : region == 2 ? 7 : 4;
    int best = -1;
    float bd = 1e9f;
    for (int i = 0; i < n; ++i) {
        const int p = sc.body[s].limb_part[set[i]];
        if (p < 0 || p >= kParts || !skin_[s] || !skin_[s]->shape[p].valid) continue;
        const PartShape &q = skin_[s]->shape[p];
        const float d = length(on_body(sc.body[s].pose[p], (q.lo + q.hi) * .5f) - at) - .35f * length(q.hi - q.lo);
        if (d < bd) { bd = d; best = p; }
    }
    return best;
}

/* --- one note after the other ------------------------------------------------ */
void Play::play(const Note &n) {
    now_ = n.now;
    std::visit([&](const auto &w) { on_note(w); }, n.what);
}
void Play::on_note(const Say &s) { host_.say(s.ev, now_, s.text.c_str()); }
void Play::on_note(const Round &r) {
    host_.round();
    if (!dir_) return;
    const bool keep = r.next && have_round_ && arena_ && arena_stage_ == r.stage && blood_ == 1;
    have_round_ = true; new_round(keep ? "next round" : "round reset", r.mode, r.stage, r.cycles, keep);
}
void Play::on_note(const Hit &h) {
    if (!dir_ || !on() || contacts_.size() >= 64) return;
    contacts_.push_back(h);
    Contact &c = contacts_.back().c;
    const int a = c.attacker;
    if (c.kind != ContactKind::Hurt || a < 0 || a >= kSlots) return;
    const bool chain = hit_move_[a] == c.move && c.tick - hit_tick_[a] <= 20 && c.tick != hit_tick_[a];
    hit_index_[a] = chain ? hit_index_[a] + 1 : c.tick == hit_tick_[a] ? hit_index_[a] : 0;
    hit_tick_[a] = c.tick; hit_move_[a] = c.move;
    c.hit_index = hit_index_[a];
}
void Play::on_note(const Release &r) {
    if (!dir_ || !on() || releases_.size() >= 64) return;
    releases_.push_back(r.r);
    releases_.back().overlay_verified = overlay_ok_;
}
void Play::on_note(const Finisher &f) {
    if (f.what == Finisher::Start) {
        fin_from_ = now_; gore_id_ = -1; gore_late_ = 7; scripted_ = true; native_tick_ = -1000;
        // Retire loose effects from combat at the final camera cut. The blood of the match stays.
        forget_pending();
        if (dir_ && on()) {
            dir_->sim().begin_finisher();
            dir_->take_fresh();
            host_.hush();
        }
    }
    else overlay_ok_ = false;
}
void Play::on_note(const Overlay &o) {
    if (overlay_ok_ || !dir_ || !on() || !o.bytes || !dir_->overlay_loaded(o.bytes->data(), o.bytes->size(), o.kind)) return;
    overlay_ok_ = true;
    TkOverlayOwnership own;
    tk_impact_ledger_get_overlay(dir_->ledger(), &own);
    saying("overlay", ",\"kind\":\"%s\",\"gen\":%llu,\"verified\":%d,\"ft\":%d", tk_overlay_kind_name(own.kind), (unsigned long long)own.overlay_gen, own.digest_verified, o.fin_tick);
}
void Play::on_note(const Stock &s) {
    if (s.index < 0 || s.index >= kStockSprites) return;
    owned_[s.index] = 0;
    if (dir_ && on() && spawned_.size() < 256) spawned_.push_back(s);
}
void Play::on_note(const StockDrawn &s) {
    if (!on() || !dir_ || blood_ != 1 || s.index < 0 || s.index >= kStockSprites || owned_[s.index] || !have_round_ || !arena_) return;
    if (scripted_) { owned_[s.index] = 1; return; }
    /* left from before we were watching, or nobody's: ours from now on */
    dir_->sim().adopt(s.pos, s.index >= kStockDrops ? 6.f : .35f, s.seed);
    owned_[s.index] = 1;
}
void Play::note(const Decision &d, const char *kind, const Contact *c) {
    host_.decided(d);
    saying("decision", ",\"kind\":\"%s\",\"committed\":%d,\"id\":\"%016llx\",\"seed\":\"%016llx\",\"reason\":\"%s\",\"profile\":\"%s\",\"a\":%d,\"v\":%d,\"move\":%d,\"hit\":%d,\"dmg\":%d,\"part\":%d,\"pos\":[%.3f,%.3f,%.3f],\"vel\":[%.2f,%.2f,%.2f]",
           kind, d.committed, (unsigned long long)d.event, (unsigned long long)d.seed, d.reason, d.profile.c_str(), c ? c->attacker : -1, c ? c->victim : -1,
           c ? c->move : -1, c ? c->hit_index : 0, c ? c->damage : 0, c ? c->victim_part : -1, c ? c->pos.x : 0.f, c ? c->pos.y : 0.f, c ? c->pos.z : 0.f,
           c ? c->velocity.x : 0.f, c ? c->velocity.y : 0.f, c ? c->velocity.z : 0.f);
}

static V3 body_local(const Pose &q, V3 p) {
    const V3 d = p - q.t;
    return {q.r[0]*d.x + q.r[3]*d.y + q.r[6]*d.z, q.r[1]*d.x + q.r[4]*d.y + q.r[7]*d.z, q.r[2]*d.x + q.r[5]*d.y + q.r[8]*d.z};
}
/* The part of a fighter that carries a wound at `at`: the one asked for, or what is left of him closest to it. */
int Play::whole_part(int s, int part, V3 at) const {
    if (!skin_[s]) return -1;
    const SkinMesh &m = *skin_[s];
    if (part >= 0 && part < m.parts && m.shape[part].valid && !((hidden_[s] >> part) & 1u)) return part;
    // A hidden joint may have flown clear of every surviving part.
    // Leave the spray free instead of dragging it along with a distant limb.
    int best = -1; float bd = .5f;
    for (int p = 0; p < m.parts; ++p) if (m.shape[p].valid && !((hidden_[s] >> p) & 1u)) {
        const PartShape &q = m.shape[p];
        const V3 l = body_local(pose_[s][p], at);
        const float d = length(l - V3{std::clamp(l.x, q.lo.x, q.hi.x), std::clamp(l.y, q.lo.y, q.hi.y), std::clamp(l.z, q.lo.z, q.hi.z)});
        if (d < bd) { bd = d; best = p; }
    }
    return best;
}
/* Every kill has a timeline of its own (finishers/gore): what is torn out of him, frame by frame of the killer's animation.
 * It needs no overlay to have been checked: the one all fighters share has none. */
void Play::kill_gore(const Scene &sc) {
    const int k = sc.killer, v = sc.victim;
    const KillGore *g = sc.fin && k >= 0 && k < kSlots && v >= 0 && v < kSlots && k != v && present_[k] && present_[v] ? kill_book().find(sc.kill()) : nullptr;
    if (!g) { gore_id_ = -1; return; }
    const int frame = sc.kill_frame();
    const bool same = gore_id_ == g->id;
    if (!same) {
        /* The head's own transform travels away from the body. Keep its original joint on the chest. */
        const int chest = sc.body[v].limb_part[7], head = sc.body[v].limb_part[14];
        neck_local_ = {};
        if (chest >= 0 && chest < skin_[v]->parts && head >= 0 && head < skin_[v]->parts)
            neck_local_ = body_local(pose_[v][chest], pose_[v][head].t);
    }
    // Never replay a hit when a pose is held or its animation loops.
    if (same && frame <= gore_clock_) return;
    const int from = same ? std::max(gore_clock_, frame - 8) : std::max(-1, frame - 1 - gore_late_);
    const int to = frame;
    gore_id_ = g->id; gore_clock_ = to;
    const V3 f = normalize({limb_[v][7].x - limb_[k][7].x, 0, limb_[v][7].z - limb_[k][7].z}, {1, 0, 0}), side{-f.z, 0, f.x};
    const auto world = [&](V3 d) { return side * d.x + V3{0, d.y, 0} + f * d.z; };
    const int hit = tkfinish::timing(g->id).hit;
    for (int i = g->first; i < g->first + g->count; ++i) {
        const GoreBeat &b = kill_book().beat(i);
        if (b.at < hit || b.floor) continue;
        for (int n = KillBook::times(b, from, to); n > 0; --n) {
            const int who = b.on_killer ? k : v;
            int limb = b.limb;
            if (sc.body[who].limb_part[limb] < 0) limb = limb > 7 && limb < 14 ? 7 : limb;      /* Oddball has no arms */
            const int own = sc.body[who].limb_part[limb];
            V3 at = limb_[who][limb];
            if (own >= 0 && skin_[who] && own < skin_[who]->parts && skin_[who]->shape[own].valid) { const PartShape &q = skin_[who]->shape[own]; at = on_body(pose_[who][own], (q.lo + q.hi) * .5f); }
            V3 dir = world(b.dir), normal = f;
            if (b.neck && own >= 0 && own < skin_[v]->parts) {
                const V3 joint = on_body(pose_[v][own], neck_local_);
                const V3 axis = normalize(at - pose_[v][own].t, {0, 1, 0});
                /* A save restored after separation may already have a distant head. */
                const float dist = length(joint - at);
                const V3 neck = dist > .05f && dist < .42f ? joint : at + axis * .22f;
                normal = normalize(neck - at, axis);
                at = neck;
                dir = side * b.dir.x + normal * b.dir.y + f * b.dir.z;
            }
            // Directional cuts without an explicit offset start at the same
            // skin point as the wound. Keep rings and whole-body blasts centred.
            if (b.wound > 0 && b.blood && !b.neck && !b.on_killer && dot(b.off, b.off) == 0 &&
                b.spray.shape != Shape::Radial && b.spray.shape != Shape::Ring &&
                own >= 0 && own < skin_[v]->parts && skin_[v]->shape[own].valid) {
                const Pose &p = pose_[v][own];
                const V3 local = body_local(p, p.t + normalize(dir, normal));
                at = on_body(p, skin_at(skin_[v]->shape[own], local));
            }
            at = at + world(b.off);
            // Compression and stilt poses can bury a joint under the tiles.
            // Only raise the source when an actual floor face is underneath.
            if (!b.on_killer && at.y < .02f) {
                V3 floor{at.x, 0, at.z};
                if (dir_->sim().floor_at(floor, floor) >= 0) at.y = std::max(at.y, floor.y);
            }
            // A radial blast expands along the impact, including vertical
            // launches and ground strikes, instead of always facing forward.
            if (!b.neck && b.spray.shape == Shape::Radial) normal = normalize(dir, f);
            if (!dir_->act(i, n, k, v, sc.body[k].limb_part[b.hand], b.on_killer ? -1 : whole_part(v, own, at), at, dir, normal, now_)) continue;
            ++events_;
            saying("act", ",\"id\":%d,\"beat\":%d,\"af\":%d,\"pos\":[%.3f,%.3f,%.3f]", g->id, i - g->first, to, at.x, at.y, at.z);
        }
    }
}

/* Once per drawn frame: what the game's logic did since the last one. */
void Play::on_note(const std::shared_ptr<const Scene> &scene) {
    const Scene &sc = *scene;
    if (!sync(sc)) { forget_pending(); return; }
    if (!have_round_) { have_round_ = true; new_round("first frame", sc.mode, sc.stage, sc.cycles); }
    if (sc.set) build_arena(*sc.set);
    const int32_t tick = now_;
    for (int s = 0; s < kSlots; ++s) {
        build_fighter(sc, s);
        if (present_[s]) std::copy(sc.body[s].pose, sc.body[s].pose + kParts, pose_[s]);
        for (int l = 0; l < kLimbs; ++l) if (tick != limb_tick_) { limb_prev_[s][l] = limb_tick_ == tick - 1 ? limb_[s][l] : sc.body[s].limb[l]; limb_[s][l] = sc.body[s].limb[l]; }
    }
    limb_tick_ = tick;
    std::vector<std::pair<V3, float>> places;     /* committed this frame, for ownership */
    scripted_ = sc.fin && sc.attacking;
    const bool contact = sc.finisher_contact();
    const bool waiting = scripted_ && !contact;
    // submit() converts world-space sources to limb-local coordinates now.
    // Waiting until the flip applies the last frame's motion a second time.
    if (contact && contact_pose_tick_ != tick) {
        for (int s = 0; s < kSlots; ++s) if (present_[s])
            dir_->sim().set_pose(s, sc.body[s].pose, skin_[s]->parts);
        contact_pose_tick_ = tick;
    }
    // A scripted kill owns the blow. Ordinary combat remains live while armed.
    if (scripted_) contacts_.clear();
    if (!contact) releases_.clear();
    for (Hit &q : contacts_) {
        Contact &c = q.c;
        if (c.attacker >= 0 && c.attacker < kSlots && c.victim >= 0 && c.victim < kSlots) {
            const auto part_of = [&](int s, int limb) { return limb >= 0 && limb < kLimbs ? sc.body[s].limb_part[limb] : -1; };
            int part = part_of(c.attacker, c.limb);
            int limb = c.limb;
            if (part < 0 && c.limb >= 15) limb = length(limb_[c.attacker][10] - c.pos) < length(limb_[c.attacker][13] - c.pos) ? 10 : 13;
            if (limb >= 0 && limb < kLimbs) { c.velocity = (limb_[c.attacker][limb] - limb_prev_[c.attacker][limb]) * 30.f; if (part < 0) part = part_of(c.attacker, limb); }
            const V3 torso = limb_[c.victim][7];
            const V3 toward = normalize({torso.x - limb_[c.attacker][7].x, 0, torso.z - limb_[c.attacker][7].z}, {1, 0, 0});
            if (length(c.velocity) < 1.2f || length(c.velocity) > 40.f) c.velocity = toward * 4.f;
            c.attacker_part = part;
            if (c.kind == ContactKind::Throw) {
                c.pos = limb_[c.victim][0]; c.pos.y = std::max(.05f, std::min(c.pos.y, .35f));
                c.victim_part = part_of(c.victim, 7);
                c.normal = {0, 1, 0};
                c.velocity = {0, -5, 0};
            } else {
                c.victim_part = struck_part(sc, c.victim, q.region, c.pos);
                if (c.victim_part >= 0) {
                    const PartShape &ps = skin_[c.victim]->shape[c.victim_part];
                    const V3 mid = on_body(sc.body[c.victim].pose[c.victim_part], (ps.lo + ps.hi) * .5f);
                    const float half = .5f * std::min({ps.hi.x - ps.lo.x, ps.hi.y - ps.lo.y, ps.hi.z - ps.lo.z});
                    V3 n = normalize(c.pos - mid, toward * -1.f);
                    if (length(c.pos - mid) > half + .22f) c.pos = mid + n * half;      /* limb centre -> skin */
                    c.normal = n;
                } else c.normal = toward * -1.f;
            }
        }
        const Decision d = dir_->contact(c);
        note(d, "contact", &c);
        if (d.committed) { ++events_; places.emplace_back(c.pos, 1.3f); }
    }
    for (FinisherRelease r : releases_) {
        if (r.killer != sc.killer || r.victim != sc.victim || !r.finisher_active) continue;
        if (!sc.brief && (r.variant != sc.fin_move || r.move != 9 || r.frame < tkfinish::timing(r.variant).hit)) continue;
        if (r.victim >= 0 && r.victim < kSlots) {
            r.victim_part = struck_part(sc, r.victim, 0, r.pos);
            if (r.killer >= 0 && r.killer < kSlots) r.facing = limb_[r.victim][7] - limb_[r.killer][7];
        }
        const Decision d = dir_->release(r);
        /* No overlay, no cue: a kill of that kind says itself what each drop of the console's blood stands for. */
        if (const KillGore *g = !d.committed && d.status == TK_IMPACT_REJECT_OVERLAY_MISMATCH && r.finisher_active && (sc.brief || r.move == 9) ? kill_book().find(sc.kill()) : nullptr;
            g && g->native >= 0 && r.killer >= 0 && r.killer < kSlots && r.victim >= 0 && r.victim < kSlots && r.killer != r.victim && tick - native_tick_ >= 5) {
            native_tick_ = tick;
            const GoreBeat &b = kill_book().beat(g->native);
            const V3 f = normalize({r.facing.x, 0, r.facing.z}, {1, 0, 0}), side{-f.z, 0, f.x};
            events_ += dir_->act(g->native, 0, r.killer, r.victim, sc.body[r.killer].limb_part[b.hand], whole_part(r.victim, r.victim_part, r.pos), r.pos, side * b.dir.x + V3{0, b.dir.y, 0} + f * b.dir.z, f, tick);
        }
        Contact c;
        c.attacker = r.killer; c.victim = r.victim; c.move = r.move; c.hit_index = r.frame; c.pos = r.pos; c.victim_part = r.victim_part;
        note(d, "release", &c);
        saying("release", ",\"site\":\"%08X\",\"frame\":%d,\"fin\":%d", r.site, r.frame, r.finisher_active);
        if (d.committed) ++events_;
    }
    /* Finishers whose own effect is not blood release on an animation step. */
    if (const int k = sc.killer, v = sc.victim; sc.fin && k >= 0 && k < kSlots && v >= 0 && v < kSlots && k != v && present_[k] && present_[v]) {
        FinisherRelease r;
        r.tick = tick; r.killer = k; r.victim = v; r.finisher_active = true; r.overlay_verified = overlay_ok_;
        r.variant = sc.fin_move; r.move = sc.move; r.frame = sc.frame;
        if (r.tick != fin_logged_) {
            fin_logged_ = r.tick;
            saying("fin_pose", ",\"id\":%d,\"move\":%d,\"af\":%d,\"vmove\":%d,\"vaf\":%d,\"clock\":%d", sc.brief ? sc.kill() : r.variant, r.move, r.frame, sc.victim_move, sc.victim_frame, sc.kill_frame());
        }
        if (const LiquidCue *q = contact && !sc.brief && r.move == 9 ? dir_->pose_cue(r) : nullptr) {
            r.pos = limb_[v][std::max(0, std::min(kLimbs - 1, q->part))];
            r.victim_part = q->part >= 0 && q->part < kLimbs ? sc.body[v].limb_part[q->part] : -1; r.facing = limb_[v][7] - limb_[k][7];
            const Decision d = dir_->release(r);
            if (d.committed) {
                Contact c;
                c.attacker = k; c.victim = v; c.move = r.move; c.hit_index = r.frame; c.pos = r.pos; c.victim_part = r.victim_part;
                note(d, "pose", &c); ++events_;
            }
        }
    }
    if (!scripted_ || gore_id_ != sc.kill()) gore_id_ = -1;
    if (contact) kill_gore(sc);
    contacts_.clear(); releases_.clear();
    for (const Stock &w : spawned_) {
        bool own = scripted_ || (w.from >= 0 && owned_[w.from]);
        for (const auto &p : places) own |= length(w.pos - p.first) < p.second;
        owned_[w.index] = own;
    }
    spawned_.clear();
    const bool moved = touch_tick_ != tick;       /* a paused picture transfers nothing */
    touch_tick_ = tick;
    for (int s = 0; s < kSlots; ++s) {
        if (!present_[s]) continue;
        dir_->sim().set_frozen(s, sc.body[s].hitstop > 0);
        const int by = sc.body[s].grabbed_by;
        if (!waiting && moved && by >= 0 && by < kSlots && by != s && present_[by])      /* grapple: hands on chest, both ways */
            for (const int hand : {10, 13}) {
                const int a = sc.body[by].limb_part[hand], b = sc.body[s].limb_part[7];
                if (a >= 0 && b >= 0 && length(limb_[by][hand] - limb_[s][7]) < .55f) dir_->sim().touch(by, a, s, b, .4f);
            }
    }
}

void Play::post_cues(const Flip &f) {
    static const uint8_t k_sound[] = {TK_GORE_SND_IMPACT, TK_GORE_SND_SPRAY, TK_GORE_SND_SPLASH_STONE, TK_GORE_SND_DRIP, TK_GORE_SND_STEP, TK_GORE_SND_SLIDE, TK_GORE_SND_CLOTH, TK_GORE_SND_CHAIN, TK_GORE_SND_STEAM, TK_GORE_SND_SPLASH_METAL, TK_GORE_SND_CRACK, TK_GORE_SND_RIP, TK_GORE_SND_PLOP};
    static_assert(sizeof k_sound == (size_t)CueType::Count, "one sound a cue");
    V3 eye{};
    const bool listener = view_origin(f, eye);
    for (const Cue &c : dir_->sim().take_cues()) {
        const float vx = (f.view[0] * c.pos.x + f.view[1] * c.pos.y + f.view[2] * c.pos.z + f.view_t[0]) / 1.6f;
        const float vy = f.view[3] * c.pos.x + f.view[4] * c.pos.y + f.view[5] * c.pos.z + f.view_t[1];
        const float vz = f.view[6] * c.pos.x + f.view[7] * c.pos.y + f.view[8] * c.pos.z + f.view_t[2];
        const float dist = std::sqrt(vx * vx + vy * vy + vz * vz);
        TkGoreCue q{};
        q.event = c.event; q.occurrence = c.occurrence;
        q.sound = k_sound[(int)c.type];
        if (c.type == CueType::Splash && (c.mat == Material::Metal || c.mat == Material::Grate)) q.sound = TK_GORE_SND_SPLASH_METAL;
        q.slot = c.slot;
        q.bright = c.mat == Material::Metal || c.mat == Material::Grate ? 230 : c.mat == Material::Tile ? 190 : c.mat == Material::Fabric ? 60 : 120;
        q.wet_tail = tkroom::atmosphere(arena_stage_).reflections;
        if (c.type == CueType::Crack) q.bright = 245;
        if (c.type == CueType::Rip) q.bright = 105;
        /* Something solid in the way: duller and a little quieter. */
        const bool behind = listener && dir_->sim().blocked(eye, c.pos + normalize(eye - c.pos, {0, 1, 0}) * .06f);
        if (behind) q.bright = (uint8_t)(q.bright / 4);
        // 44,100 Hz / 120 substeps, rounded once per cue.
        q.delay = ((uint32_t)c.step * 44100u + 60u) / 120u;
        q.gain = std::min(1.f, std::sqrt(std::max(0.f, c.energy)) * .5f) * std::min(1.f, 6.f / std::max(2.f, dist)) * (behind ? .75f : 1.f);
        // Keep the direct sound on screen. As it moves behind a wall or
        // the listener, favour the room return over hard stereo separation.
        const float azimuth = vx / std::sqrt(vx * vx + std::max(.64f, vz * vz));
        q.pan = std::clamp(azimuth * 1.48f, -1.f, 1.f) * (behind ? .65f : vz < 0 ? .78f : 1.f);
        host_.cue(q, c);
    }
}

/* The game takes a limb off by hiding its parts: what stays there spurts. Once a part, for they blink out for the camera too. */
void Play::cut_off(const Flip &f, int32_t tick) {
    const int s = f.finisher;
    if (s < 0 || s >= kSlots) { cut_of_ = -1; return; }
    if (cut_of_ != s) { cut_of_ = s; cut_ = f.body[s].hidden; }
    if (!(overlay_ok_ || kill_book().find(f.scene->kill())) || !present_[s] || !skin_[s] || f.killer_who == 10) return;
    const SkinMesh &m = *skin_[s];
    const uint32_t gone = f.body[s].hidden & ~cut_;
    const Pose *pose = f.scene->body[s].pose;
    cut_ |= gone;
    if (!gone || !f.body[s].drawn || s != f.scene->victim || !f.scene->finisher_contact()) return;
    int made = 0;
    for (int h = 0; h < m.parts && made < 3; ++h) {
        if (!((gone >> h) & 1u) || !m.shape[h].valid) continue;
        const V3 joint = pose[h].t;
        float best = .10f; int keep = -1; V3 mid;
        for (int p = 0; p < m.parts; ++p) {
            const PartShape &q = m.shape[p];
            if (!q.valid || ((f.body[s].hidden >> p) & 1u)) continue;
            const V3 l = body_local(pose[p], joint);
            const V3 c{std::max(q.lo.x, std::min(q.hi.x, l.x)), std::max(q.lo.y, std::min(q.hi.y, l.y)), std::max(q.lo.z, std::min(q.hi.z, l.z))};
            if (const float a = length(l - c); a < best) { best = a; keep = p; mid = on_body(pose[p], (q.lo + q.hi) * .5f); }
        }
        if (keep < 0) continue;
        const V3 out = normalize(on_body(pose[h], (m.shape[h].lo + m.shape[h].hi) * .5f) - joint, normalize(joint - mid));
        if (!dir_->severed(f.scene->killer, s, keep, h, joint, out, tick)) continue;
        ++made; ++events_;
        saying("severed", ",\"part\":%d,\"stays\":%d,\"pos\":[%.3f,%.3f,%.3f]", h, keep, joint.x, joint.y, joint.z);
    }
}

void Play::on_note(const std::shared_ptr<const Flip> &flip) {
    const Flip &f = *flip;
    if (!dir_ || !on() || blood_ != 1 || !data_ok_ || !f.drew || !arena_ || !f.scene) { host_.unseen(f); return; }
    Sim &sim = dir_->sim();
    const int32_t tick = now_;
    for (int s = 0; s < kSlots; ++s) hidden_[s] = f.body[s].hidden;
    const int32_t passed = tick != sim_tick_ ? 1 : 0;
    if (tick != sim_tick_) {
        for (int s = 0; s < kSlots; ++s) if (present_[s]) {
            if (contact_pose_tick_ != tick) sim.set_pose(s, f.scene->body[s].pose, skin_[s]->parts);
            sim.detach(s, f.body[s].hidden);
        }
        cut_off(f, tick);
        int32_t steps = tick - sim_tick_;
        if (steps < 0 || steps > 8) steps = 1;                 /* never catch up a gap */
        // Keep contact prints from old stains, but a wind-up must not fling
        // blood off a coated limb before the scripted blow.
        const bool shed = !f.scene->fin || f.scene->finisher_contact();
        for (int32_t i = steps - 1; i >= 0; --i) sim.tick(tick - i, shed);
        sim_tick_ = tick;
    }
    if (!f.camera) return;
    sim.set_view(f.view, f.view_t, f.h);
    // Cain's fire can light the arena during a wind-up. Scorch only after the hit.
    const bool alight = f.finisher >= 0 && f.finisher < kSlots && overlay_ok_ && f.killer_who == 10 &&
        tick - fin_from_ >= 33 && f.finisher == f.scene->victim && f.scene->finisher_contact();
    for (int s = 0; s < kSlots; ++s) {
        if (burn_of_[s] != dir_->actor_generation(s) || (tick < fin_from_)) { burn_[s] = 0; burn_of_[s] = dir_->actor_generation(s); }
        if (alight && s == f.finisher && passed) {
            if (burn_[s] == 0) burn_from_[s] = tick;
            burn_[s] = std::min(1.f, burn_[s] + 1.f / 75.f);
        }
    }
    post_cues(f);
    host_.sealed(flip, std::exchange(events_, 0));
}

} // namespace tkgore
