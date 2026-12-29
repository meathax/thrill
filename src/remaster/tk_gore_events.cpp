#include "tk_gore_events.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

namespace tkgore {
namespace {
#include "tk_gore_profiles_data.inc"

/* --- minimal strict JSON (objects, arrays, strings, numbers, booleans) --- */
struct Json {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    bool flag = false;
    double num = 0;
    std::string str;
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> fields;
    const Json *get(const char *k) const {
        for (const auto &f : fields) if (f.first == k) return &f.second;
        return nullptr;
    }
};
struct Parser {
    const char *p;
    int depth = 0;
    void ws() { while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') ++p; }
    bool lit(const char *s) { const size_t n = std::strlen(s); if (std::strncmp(p, s, n)) return false; p += n; return true; }
    bool string(std::string &o) {
        if (*p++ != '"') return false;
        for (; *p && *p != '"'; ++p) {
            if ((unsigned char)*p < 32) return false;
            if (*p == '\\') { ++p; if (*p != '"' && *p != '\\' && *p != '/') return false; }
            o += *p;
        }
        return *p++ == '"';
    }
    bool value(Json &o) {
        ws();
        if (++depth > 16) return false;
        bool ok = false;
        if (*p == '{' || *p == '[') {
            const bool obj = *p == '{';
            const char end = obj ? '}' : ']';
            o.kind = obj ? Json::Object : Json::Array;
            ++p; ws();
            if (*p == end) { ++p; ok = true; }
            while (!ok) {
                Json v;
                std::string key;
                ws();
                if (obj) { if (!string(key)) return false; ws(); if (*p++ != ':') return false; if (o.get(key.c_str())) return false; }
                if (!value(v)) return false;
                if (obj) o.fields.emplace_back(std::move(key), std::move(v)); else o.items.push_back(std::move(v));
                ws();
                if (*p == ',') { ++p; continue; }
                if (*p++ != end) return false;
                ok = true;
            }
        } else if (*p == '"') { o.kind = Json::String; ok = string(o.str); }
        else if (lit("true")) { o.kind = Json::Bool; o.flag = ok = true; }
        else if (lit("false")) { o.kind = Json::Bool; ok = true; }
        else if (lit("null")) ok = true;
        else {
            char *e = nullptr;
            if (*p != '-' && (*p < '0' || *p > '9')) return false;
            o.kind = Json::Number; o.num = std::strtod(p, &e); ok = e != p && std::isfinite(o.num); p = e;
        }
        --depth;
        return ok;
    }
};
bool parse(const char *t, Json &o) {
    if (!t) return false;
    Parser p{t};
    if (!p.value(o) || o.kind != Json::Object) return false;
    p.ws();
    return !*p.p;
}
bool fail(std::string *err, const std::string &m) { if (err) *err = m; return false; }
bool num(const Json &o, const char *k, double lo, double hi, double &out) {
    const Json *v = o.get(k);
    if (!v || v->kind != Json::Number || v->num < lo || v->num > hi) return false;
    out = v->num;
    return true;
}
std::string text(const Json &o, const char *k) { const Json *v = o.get(k); return v && v->kind == Json::String ? v->str : std::string(); }

/* Anything that is not liquid has no field here and is refused by name, so an
 * old finisher profile cannot smuggle in damage, parts or fragments. */
const char *const k_banned[] = {"fragment", "damage_mask", "wound", "sever", "cut_cap", "debris", "organ", "dismember", "hidden_part", "chunk", "bruise", "tear"};
const char *banned_key(const Json &o) {
    for (const auto &f : o.fields) {
        if (f.first != "severity") for (const char *b : k_banned) if (f.first.find(b) != std::string::npos) return b;
        if (const char *b = banned_key(f.second)) return b;
    }
    for (const Json &i : o.items) if (const char *b = banned_key(i)) return b;
    return nullptr;
}
bool header(const Json &r, const char *type, std::string *err) {
    double v = 0;
    if (!num(r, "schema_version", 1, 1, v)) return fail(err, "unsupported schema_version");
    if (text(r, "pack_type") != type) return fail(err, std::string("pack_type must be ") + type);
    if (text(r, "revision_key") != TK_IMPACT_REVISION_KEY) return fail(err, "wrong game revision");
    if (!num(r, "tick_hz", 30, 30, v)) return fail(err, "tick_hz must be 30");
    if (const char *b = banned_key(r)) return fail(err, std::string("non-liquid directive: ") + b);
    return true;
}
bool spray(const Json &o, SprayProfile &p, std::string *err) {
    const std::string id = text(o, "id");
    if (id.empty() || id.size() >= sizeof p.name) return fail(err, "profile id missing or too long");
    Shape s;
    if (!shape_from_name(text(o, "shape").c_str(), s)) return fail(err, id + ": unknown shape");
    p = SprayProfile{};
    p.shape = s;
    std::snprintf(p.name, sizeof p.name, "%s", id.c_str());
    double ml, drops, rib, speed, spread, lift, mist, rel, acc;
    if (!num(o, "volume_ml", 1, 250, ml) || !num(o, "drops", 4, 1200, drops) || !num(o, "ribbons", 0, 64, rib) ||
        !num(o, "speed", .2, 14, speed) || !num(o, "spread_deg", 1, 180, spread) || !num(o, "lift", -2, 3, lift) ||
        !num(o, "mist", 0, .3, mist) || !num(o, "release_ticks", 0, 90, rel) || !num(o, "accent", 0, 2, acc))
        return fail(err, id + ": value missing or out of range");
    p.volume_ml = (float)ml; p.drops = (uint16_t)drops; p.ribbons = (uint8_t)rib; p.speed = (float)speed;
    p.spread_deg = (float)spread; p.lift = (float)lift; p.mist = (float)mist; p.release_ticks = (uint8_t)rel; p.accent = (float)acc;
    return true;
}
} // namespace

uint32_t crc32(const void *data, size_t n) {
    uint32_t c = ~0u;
    for (const uint8_t *b = (const uint8_t *)data; n--; ++b) {
        c ^= *b;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

bool ProfileSet::load_spray(const char *json, std::string *err) {
    Json r;
    if (!parse(json, r)) return fail(err, "not valid JSON");
    if (!header(r, "gore_spray_profiles", err)) return false;
    const Json *pr = r.get("profiles"), *ru = r.get("rules"), *mv = r.get("moves");
    if (!pr || !ru || !mv || pr->items.empty() || pr->items.size() > 32 || ru->items.empty() || ru->items.size() > 64)
        return fail(err, "profiles, rules or moves missing");
    std::vector<SprayProfile> P;
    std::vector<Rule> R;
    std::vector<MoveInfo> M;
    const auto index = [&](const std::string &id) {
        for (size_t i = 0; i < P.size(); ++i) if (id == P[i].name) return (int)i;
        return -1;
    };
    for (const Json &j : pr->items) {
        SprayProfile p;
        if (!spray(j, p, err)) return false;
        if (index(p.name) >= 0) return fail(err, std::string("duplicate profile ") + p.name);
        P.push_back(p);
    }
    static const std::pair<const char *, LimbClass> limbs[] = {{"", LimbClass::Any}, {"arm", LimbClass::Arm}, {"leg", LimbClass::Leg}, {"weapon", LimbClass::Weapon}, {"body", LimbClass::Body}};
    static const std::pair<const char *, Motion> motions[] = {{"", Motion::Any}, {"up", Motion::Up}, {"down", Motion::Down}, {"side", Motion::Side}};
    for (const Json &j : ru->items) {
        Rule q;
        bool a = false, b = false;
        q.profile = index(text(j, "profile"));
        for (const auto &l : limbs) if (text(j, "limb") == l.first) { q.limb = l.second; a = true; }
        for (const auto &m : motions) if (text(j, "motion") == m.first) { q.motion = m.second; b = true; }
        const std::string kind = text(j, "contact");
        q.thrown = kind == "throw";
        double d = 0;
        if (j.get("min_damage") && !num(j, "min_damage", 0, 255, d)) return fail(err, "rule damage out of range");
        q.min_damage = (int)d;
        if (q.profile < 0 || !a || !b || (!kind.empty() && !q.thrown)) return fail(err, "rule refers to something unknown");
        R.push_back(q);
    }
    for (const Json &f : mv->items) {
        double lo, hi;
        const Json *d = f.get("damaging");
        if (!num(f, "first_id", 0, 4095, lo) || !num(f, "end_id", 0, 4096, hi) || !d) return fail(err, "move range missing");
        for (const Json &m : d->items) {
            MoveInfo i;
            char *e = nullptr;
            if (m.items.size() != 3 || m.items[0].kind != Json::Number || m.items[1].kind != Json::Number || m.items[2].str.size() != 8) return fail(err, "malformed move entry");
            if (m.items[0].num < lo || m.items[0].num >= hi || m.items[1].num < 0 || m.items[1].num > 255) return fail(err, "move ID outside its fighter");
            i.id = (uint16_t)m.items[0].num; i.damage = (uint8_t)m.items[1].num;
            i.crc = (uint32_t)std::strtoul(m.items[2].str.c_str(), &e, 16);
            if (*e) return fail(err, "malformed move checksum");
            M.push_back(i);
        }
    }
    std::sort(M.begin(), M.end(), [](const MoveInfo &a, const MoveInfo &b) { return a.id < b.id; });
    for (size_t i = 1; i < M.size(); ++i) if (M[i].id == M[i - 1].id) return fail(err, "duplicate move ID");
    if (M.empty()) return fail(err, "no moves");
    profiles_ = std::move(P); rules_ = std::move(R); moves_ = std::move(M);
    return true;
}

bool ProfileSet::load_cues(const char *json, std::string *err) {
    Json r;
    if (!parse(json, r)) return fail(err, "not valid JSON");
    if (!header(r, "gore_liquid_cues", err)) return false;
    const Json *ov = r.get("overlays");
    if (!ov || ov->items.size() > 11) return fail(err, "overlays missing");
    std::vector<OverlayCues> out;
    for (const Json &o : ov->items) {
        OverlayCues oc;
        for (int k = TK_OVL_KTOR; k <= TK_OVL_KFIR; ++k)
            if (text(o, "overlay") == tk_overlay_kind_name((TkOverlayKind)k)) oc.kind = (TkOverlayKind)k;
        const Json *cs = o.get("cues");
        if (oc.kind == TK_OVL_NONE || !cs || cs->items.empty() || cs->items.size() > 8) return fail(err, "unknown overlay or no cues");
        for (const OverlayCues &x : out) if (x.kind == oc.kind) return fail(err, "duplicate overlay");
        for (const Json &c : cs->items) {
            LiquidCue q;
            if (!spray(c, q.spray, err)) return false;
            q.id = q.spray.name;
            const std::string snd = text(c, "sound");
            if (snd == "chain") q.spray.sound = (uint8_t)CueType::Chain;
            else if (snd == "steam") q.spray.sound = (uint8_t)CueType::Steam;
            else if (snd == "ticks") q.spray.sound = (uint8_t)CueType::Ticks;
            else if (!snd.empty()) return fail(err, q.id + ": unknown sound");
            const Json *vr = c.get("variants");
            double at = -1, part = -1;
            if (vr) for (const Json &x : vr->items) {
                if (x.kind != Json::Number || x.num < 0 || x.num > 255) return fail(err, q.id + ": bad finisher ID");
                q.variants.push_back((int)x.num);
            }
            if (c.get("at_frame") && (!num(c, "at_frame", 1, 4096, at) || !num(c, "limb", 0, 14, part) || q.variants.empty())) return fail(err, q.id + ": bad animation step");
            q.at_frame = (int)at; q.part = (int)part;
            const Json *st = c.get("sites"), *fr = c.get("frames"), *ve = c.get("velocity");
            double sev = 1;
            if ((!st || st->items.empty()) == (q.at_frame < 0) || (st && st->items.size() > 32)) return fail(err, q.id + ": needs call sites or an animation step");
            if (st) for (const Json &s : st->items) {
                char *e = nullptr;
                const uint32_t a = (uint32_t)std::strtoul(s.str.c_str(), &e, 16);
                if (s.str.empty() || *e || a < 0x80010000u || a >= TK_OCT98_OVERLAY_END_MAX_VA || (a & 3)) return fail(err, q.id + ": bad call site");
                q.sites.push_back(a);
            }
            if (fr) {
                if (fr->items.size() != 2 || fr->items[0].num < 0 || fr->items[1].num < fr->items[0].num || fr->items[1].num > 4096) return fail(err, q.id + ": bad frames");
                q.from_frame = (int)fr->items[0].num; q.to_frame = (int)fr->items[1].num;
            }
            if (!ve || ve->items.size() != 3) return fail(err, q.id + ": velocity missing");
            for (const Json &v : ve->items) if (v.kind != Json::Number || std::fabs(v.num) > 14) return fail(err, q.id + ": velocity out of range");
            q.velocity = {(float)ve->items[0].num, (float)ve->items[1].num, (float)ve->items[2].num};
            if (c.get("severity") && !num(c, "severity", .2, 2.5, sev)) return fail(err, q.id + ": severity out of range");
            q.severity = (float)sev;
            for (const LiquidCue &x : oc.cues) if (x.id == q.id) return fail(err, "duplicate cue " + q.id);
            oc.cues.push_back(std::move(q));
        }
        out.push_back(std::move(oc));
    }
    overlays_ = std::move(out);
    return true;
}
static bool material(const Json &o, const char *k, Material &m) {
    static const char *const names[] = {"tile", "stone", "metal", "grate", "fabric", "skin", "leather", "water"};
    const std::string v = text(o, k);
    for (int i = 0; i < (int)Material::Count; ++i) if (v == names[i]) { m = (Material)i; return true; }
    return false;
}
bool ProfileSet::load_receivers(const char *json, std::string *err) {
    Json r;
    if (!parse(json, r)) return fail(err, "not valid JSON");
    if (!header(r, "gore_receivers", err)) return false;
    const Json *st = r.get("stages"), *co = r.get("costume");
    if (!st || !co || st->items.empty() || st->items.size() > 32 || co->items.size() != 11) return fail(err, "stages or costume missing");
    std::vector<Stage> S;
    std::vector<Costume> C;
    for (const Json &o : st->items) {
        Stage s;
        double id;
        if (!num(o, "stage_id", 0, 63, id) || !material(o, "floor", s.m[0]) || !material(o, "wall", s.m[1]) || !material(o, "ceiling", s.m[2]) || !material(o, "below", s.m[3]))
            return fail(err, "stage entry invalid");
        s.id = (int)id;
        for (const Stage &x : S) if (x.id == s.id) return fail(err, "duplicate stage");
        S.push_back(s);
    }
    static const char *const part[] = {"head", "chest", "arms", "hands", "legs", "feet"};
    for (const Json &o : co->items) {
        Costume c;
        for (int i = 0; i < 6; ++i) if (!material(o, part[i], c.m[i])) return fail(err, "costume entry invalid");
        C.push_back(c);
    }
    stages_ = std::move(S); costumes_ = std::move(C);
    return true;
}
Material ProfileSet::receiver(int stage, V3 n, V3 mid) const {
    for (const Stage &s : stages_) if (s.id == stage) return mid.y < -.2f && n.y > .5f ? s.m[3] : n.y > .6f ? s.m[0] : n.y < -.6f ? s.m[2] : s.m[1];
    return Material::Stone;
}
Material ProfileSet::costume_material(int who, int part, int count) const {
    if (who < 0 || who >= (int)costumes_.size()) return Material::Fabric;
    const Costume &c = costumes_[(size_t)who];
    if (part == count - 1) return c.m[0];
    if (part == 0) return c.m[4];
    if (part <= 6) return part % 3 == 0 ? c.m[5] : c.m[4];
    return part == 7 ? c.m[1] : part == 10 || part == 13 ? c.m[3] : c.m[2];
}
bool ProfileSet::load_embedded(std::string *err) {
    return load_spray(k_gore_spray_json, err) && load_receivers(k_gore_receivers_json, err) && load_cues(k_gore_cues_json, err);
}

/* --- the kills' own timelines ---------------------------------------------- */
namespace {
const char *const k_limb[] = {"pelvis", "thigh_a", "shin_a", "foot_a", "thigh_b", "shin_b", "foot_b", "chest", "arm_a", "elbow_a", "hand_a", "arm_b", "elbow_b", "hand_b", "head"};
int limb_named(const std::string &s) { for (int i = 0; i < 15; ++i) if (s == k_limb[i]) return i; return -1; }
bool vec(const Json *v, float most, V3 &o) {
    if (!v || v->items.size() != 3) return false;
    for (const Json &i : v->items) if (i.kind != Json::Number || std::fabs(i.num) > most) return false;
    o = {(float)v->items[0].num, (float)v->items[1].num, (float)v->items[2].num};
    return true;
}
/* "name:3-6*1.2~0.5": three to six of them, a fifth larger, every second time. */
bool piece(const std::string &t, GorePiece &o) {
    static const std::pair<const char *, std::vector<Prop>> groups[] = {
        {"meat", {Prop::meat_a, Prop::meat_b, Prop::meat_c}}, {"scrap", {Prop::scrap_a, Prop::scrap_b, Prop::scrap_c}}, {"shard", {Prop::shard_a, Prop::shard_b, Prop::shard_c}},
        {"skin", {Prop::flank, Prop::hide}}, {"organ", {Prop::heart, Prop::liver, Prop::stomach, Prop::lung, Prop::kidney}}};
    const size_t end = t.find_first_of(":*~");
    const std::string name = t.substr(0, end);
    o = GorePiece{};
    for (const auto &g : groups) if (name == g.first) o.of = g.second;
    static const char *const k_names[kProps] = {
#define X(name, ...) #name,
#include "tk_gore_props.inc"
#undef X
    };
    if (o.of.empty()) for (int i = 0; i < kProps; ++i) if (name == k_names[i]) o.of = {(Prop)i};
    if (o.of.empty()) return false;
    const char *p = end == std::string::npos ? "" : t.c_str() + end;
    while (*p) {
        const char what = *p++;
        char *q = nullptr;
        const double v = std::strtod(p, &q);
        if (q == p || !(v >= 0) || v > 40) return false;
        p = q;
        if (what == ':') {
            o.lo = o.hi = (uint8_t)v;
            if (*p == '-') { const double w = std::strtod(++p, &q); if (q == p || w < v || w > 40) return false; o.hi = (uint8_t)w; p = q; }
        } else if (what == '*') { if (v < .2 || v > 2.5) return false; o.scale = (float)v; }
        else if (what == '~') { if (v > 1) return false; o.chance = (float)v; }
        else return false;
    }
    return true;
}
bool pieces(const Json &b, const char *k, std::vector<GorePiece> &o, std::string *err) {
    const Json *v = b.get(k);
    if (!v) return true;
    if (v->kind != Json::Array || v->items.size() > 24) return fail(err, std::string(k) + ": not a list of pieces");
    for (const Json &i : v->items) { GorePiece p; if (!piece(i.str, p)) return fail(err, std::string(k) + ": no such piece: " + i.str); o.push_back(std::move(p)); }
    return true;
}
/* Ways for blood to leave a body, each to be bent by the beat. */
bool blood_named(const std::string &s, SprayProfile &p) {
    static const struct { const char *name; Shape shape; float ml; int drops, ribbons; float speed, spread, lift, mist; int ticks; float accent; } t[] = {
        {"burst", Shape::Radial, 240, 700, 22, 5.6f, 80, .35f, .08f, 14, 1.f}, {"jet", Shape::Rising, 220, 460, 28, 6.f, 9, 1.f, .04f, 44, .9f}, {"fountain", Shape::Rising, 250, 640, 30, 6.8f, 16, 2.2f, .06f, 66, .9f},
        {"fan", Shape::Fan, 220, 520, 30, 6.4f, 62, .35f, .06f, 24, .9f}, {"sheet", Shape::Sheet, 210, 420, 34, 5.8f, 12, .25f, .05f, 24, .9f}, {"ring", Shape::Ring, 230, 560, 14, 4.8f, 24, .1f, .05f, 16, 1.1f},
        {"spurt", Shape::Compact, 90, 190, 10, 5.f, 18, .3f, .04f, 10, .7f}, {"pour", Shape::Compact, 200, 260, 26, 1.6f, 26, -.2f, .01f, 70, .5f}, {"steam", Shape::Rising, 40, 60, 0, 3.f, 24, 1.8f, .3f, 24, .5f}};
    for (const auto &q : t) if (s == q.name) {
        p = SprayProfile{}; std::snprintf(p.name, sizeof p.name, "%s", q.name);
        p.shape = q.shape; p.volume_ml = q.ml; p.drops = (uint16_t)q.drops; p.ribbons = (uint8_t)q.ribbons; p.speed = q.speed; p.spread_deg = q.spread; p.lift = q.lift; p.mist = q.mist; p.release_ticks = (uint8_t)q.ticks; p.accent = q.accent;
        if (s == "steam") p.sound = (uint8_t)CueType::Steam;
        return true;
    }
    return false;
}
/* A number that may be left out, but not be wrong. */
bool may(const Json &o, const char *k, double lo, double hi, float &v) { if (!o.get(k)) return true; double d; if (!num(o, k, lo, hi, d)) return false; v = (float)d; return true; }
bool may(const Json &o, const char *k, double lo, double hi, int &v) { float f = (float)v; if (!may(o, k, lo, hi, f)) return false; v = (int)f; return true; }
bool gore_beat(const Json &j, GoreBeat &b, bool timed, std::string *err) {
    static const char *const known[] = {"at", "every", "until", "on", "of", "count", "ring", "high", "off", "dir", "spread", "blood", "ml", "speed", "cone", "ticks", "lift", "mist", "force", "gush", "artery", "drench", "wound", "deep", "long", "toss", "hold", "for", "hand", "stick", "stick_for", "ropes", "note"};
    for (const auto &f : j.fields) if (std::none_of(std::begin(known), std::end(known), [&](const char *k) { return f.first == k; })) return fail(err, "unknown word " + f.first);
    double at = 0;
    if (timed && !num(j, "at", 0, 4096, at)) return fail(err, "at: the frame is missing");
    b.at = timed ? (int)at : -1;
    const auto flag = [&](const char *k) { const Json *v = j.get(k); return v && v->kind == Json::Bool && v->flag; };
    if (!may(j, "every", 1, 400, b.every) || !may(j, "until", 0, 4096, b.until) || (b.every > 0) != (b.until > 0) || (b.until && b.until < b.at)) return fail(err, "every and until belong together");
    if (text(j, "on") == "floor") {
        const Json *ring = j.get("ring");
        if (j.get("of") || j.get("hold") || j.get("stick") || j.get("wound") || j.get("artery")) return fail(err, "the floor has no limbs");
        if (!may(j, "count", 1, 16, b.count) || !may(j, "high", 0, 5, b.high)) return fail(err, "count or high out of range");
        if (ring) {
            if (ring->kind != Json::Array || ring->items.size() != 2) return fail(err, "ring: nearest and farthest");
            for (const Json &q : ring->items) if (q.kind != Json::Number || q.num < 0 || q.num > 4) return fail(err, "ring: 0 to 4 metres");
            b.near_ = (float)ring->items[0].num; b.far_ = (float)ring->items[1].num;
            if (b.far_ < b.near_) return fail(err, "ring: nearest and farthest");
        }
        b.floor = true;
    } else if (j.get("ring") || j.get("count") || j.get("high")) return fail(err, "ring, count and high are for the floor");
    else if (text(j, "on") == "neck") {
        if (!timed || j.get("of")) return fail(err, "neck: timed victim beats only");
        b.neck = true;
        b.limb = 7;
    }
    else if (j.get("on")) { const int l = limb_named(text(j, "on")); if (l < 0) return fail(err, "on: no such limb"); b.limb = (int8_t)l; }
    if (j.get("hand")) { const int l = limb_named(text(j, "hand")); if (l < 0) return fail(err, "hand: no such limb"); b.hand = (int8_t)l; }
    if (j.get("of")) { if (text(j, "of") != "killer") return fail(err, "of: only killer"); b.on_killer = true; }
    if ((j.get("off") && !vec(j.get("off"), 1.5f, b.off)) || (j.get("dir") && !vec(j.get("dir"), 12.f, b.dir))) return fail(err, "off or dir out of range");
    if (j.get("blood")) {
        if (!blood_named(text(j, "blood"), b.spray)) return fail(err, "blood: no such kind");
        b.blood = true;
        const float ml = b.spray.volume_ml; int ticks = b.spray.release_ticks;
        if (!may(j, "ml", 1, 1200, b.spray.volume_ml) || !may(j, "speed", .2, 12, b.spray.speed) || !may(j, "cone", 1, 180, b.spray.spread_deg) || !may(j, "ticks", 0, 120, ticks) || !may(j, "lift", -2, 3, b.spray.lift) || !may(j, "mist", 0, .3, b.spray.mist)) return fail(err, "blood: value out of range");
        const float more = std::sqrt(b.spray.volume_ml / ml);
        b.spray.release_ticks = (uint8_t)ticks; b.spray.drops = (uint16_t)std::min(1500.f, (float)b.spray.drops * more); b.spray.ribbons = (uint8_t)std::min(60.f, (float)b.spray.ribbons * more);
    }
    if (!may(j, "spread", 0, 3, b.spread) || !may(j, "force", .2, 2.5, b.severity) || !may(j, "drench", 0, 300, b.drench) || !may(j, "wound", 0, .16, b.wound) || !may(j, "deep", 0, 1, b.deep) || !may(j, "long", 1, 7, b.stretch) || !may(j, "for", .1, 60, b.hold_for) || !may(j, "stick_for", .1, 60, b.stick_for)) return fail(err, "value out of range");
    b.gush = flag("gush"); b.artery = flag("artery");
    if (!pieces(j, "toss", b.toss, err) || !pieces(j, "hold", b.hold, err) || !pieces(j, "stick", b.stick, err)) return false;
    if (const Json *v = j.get("ropes")) {
        if (v->kind != Json::Array || v->items.size() > 6) return fail(err, "ropes: not a list");
        for (const Json &i : v->items) {
            GoreRope q;
            const std::string kind = text(i, "kind");
            if (kind == "sinew") { q.kind = Meat::Sinew; q.radius = .007f; q.nodes_lo = 7; q.nodes_hi = 12; } else if (!kind.empty() && kind != "gut") return fail(err, "ropes: gut or sinew");
            int lo = 1, hi = 0, a = q.nodes_lo, z = q.nodes_hi;
            if (!may(i, "count", 1, 10, lo) || !may(i, "most", 1, 10, hi) || !may(i, "nodes", 3, 48, a) || !may(i, "nodes_most", 3, 48, z) || !may(i, "radius", .002, .045, q.radius) || !may(i, "for", .1, 60, q.hold)) return fail(err, "ropes: value out of range");
            const auto on = [&](const char *k) { const Json *w = i.get(k); return w && w->kind == Json::Bool && w->flag; };
            q.lo = (uint8_t)lo; q.hi = (uint8_t)std::max(lo, hi); q.nodes_lo = (uint8_t)a; q.nodes_hi = (uint8_t)std::max(a, z); q.loose = on("loose"); q.pulled = on("pulled");
            b.ropes.push_back(q);
        }
    }
    static const struct { Meat kind; float half; } k_made[kProps] = {
#define X(name, kind, x, y, z) {Meat::kind, x + y + z},
#include "tk_gore_props.inc"
#undef X
    };
    for (const auto *l : {&b.toss, &b.hold, &b.stick}) for (const GorePiece &q : *l) for (const Prop k : q.of) {
        const auto &m = k_made[(size_t)k];
        b.bone |= m.kind == Meat::Bone || m.kind == Meat::Tooth; b.flesh |= m.kind != Meat::Bone && m.kind != Meat::Tooth; b.heavy |= l == &b.toss && m.half > .16f;
    }
    b.flesh |= !b.ropes.empty() || b.wound > 0;
    return true;
}
} // namespace

bool KillBook::load(const char *json, std::string *err) {
    Json r;
    double v;
    if (!parse(json, r)) return fail(err, "not valid JSON");
    if (!num(r, "schema_version", 1, 1, v) || text(r, "pack_type") != "kill_gore" || text(r, "revision_key") != TK_IMPACT_REVISION_KEY || !num(r, "tick_hz", 30, 30, v)) return fail(err, "not a kill_gore file of this game");
    const Json *ks = r.get("kills");
    if (!ks || ks->items.empty() || ks->items.size() > 16) return fail(err, "kills missing");
    std::vector<KillGore> K; std::vector<GoreBeat> B;
    for (const Json &j : ks->items) {
        KillGore k;
        const Json *bs = j.get("beats");
        if (!num(j, "id", 0, 255, v) || !bs || bs->items.size() > 64) return fail(err, "a kill without id or beats");
        k.id = (int)v; k.what = text(j, "what");
        const std::string name = "kill " + std::to_string(k.id);
        if (find(k.id) || std::any_of(K.begin(), K.end(), [&](const KillGore &q) { return q.id == k.id; })) return fail(err, name + " is there twice");
        std::string why;
        if (const Json *n = j.get("native")) { GoreBeat b; if (!gore_beat(*n, b, false, &why)) return fail(err, name + ", native: " + why); k.native = (int)(beats_.size() + B.size()); B.push_back(std::move(b)); }
        k.first = (int)(beats_.size() + B.size());
        for (const Json &q : bs->items) { GoreBeat b; if (!gore_beat(q, b, true, &why)) return fail(err, name + ", beat " + std::to_string((int)beats_.size() + (int)B.size() - k.first) + ": " + why); B.push_back(std::move(b)); }
        k.count = (int)(beats_.size() + B.size()) - k.first;
        K.push_back(std::move(k));
    }
    if (beats_.size() + B.size() > 4000) return fail(err, "too many beats");
    std::move(K.begin(), K.end(), std::back_inserter(kills_)); std::move(B.begin(), B.end(), std::back_inserter(beats_));
    return true;
}
int KillBook::times(const GoreBeat &b, int from, int to) {
    if (b.at < 0 || to < b.at || to <= from) return 0;
    if (!b.every) return from < b.at;
    const auto upto = [&](int f) { return f < b.at ? 0 : (std::min(f, b.until) - b.at) / b.every + 1; };
    return upto(to) - upto(from);
}
const KillBook &kill_book() {
    static const KillBook book = [] {
        KillBook b;
        std::string err;
        const char *dir = std::getenv("TK_GORE_KILLS");
        if (dir && *dir) {
            std::error_code ec;
            std::vector<std::filesystem::path> files;
            for (const auto &e : std::filesystem::directory_iterator(std::filesystem::u8path(dir), ec)) if (e.path().extension() == ".json") files.push_back(e.path());
            std::sort(files.begin(), files.end());
            for (const auto &f : files) {
                std::ifstream in(f, std::ios::binary);
                const std::string t((std::istreambuf_iterator<char>(in)), {});
                if (!b.load(t.c_str(), &err)) std::fprintf(stderr, "[gore] %s: %s\n", f.filename().string().c_str(), err.c_str());
            }
            return b;
        }
        for (const char *t : k_gore_kills_json) if (t && !b.load(t, &err)) std::fprintf(stderr, "[gore] kills: %s\n", err.c_str());
        return b;
    }();
    return book;
}

const MoveInfo *ProfileSet::find_move(int id) const {
    const auto it = std::lower_bound(moves_.begin(), moves_.end(), id, [](const MoveInfo &m, int v) { return m.id < v; });
    return it != moves_.end() && it->id == id ? &*it : nullptr;
}
int ProfileSet::select(LimbClass limb, Motion motion, int damage, bool thrown) const {
    for (const Rule &r : rules_)
        if (r.thrown == thrown && (r.limb == LimbClass::Any || r.limb == limb) && (r.motion == Motion::Any || r.motion == motion) && damage >= r.min_damage) return r.profile;
    return -1;
}

/* --- director ------------------------------------------------------------ */

Director::Director() : ledger_(tk_impact_ledger_create(TK_IMPACT_MAX_EVENTS)) {}
Director::~Director() { tk_impact_ledger_destroy(ledger_); }
uint64_t Director::round_epoch() const { return tk_impact_ledger_match_epoch(ledger_); }

void Director::begin_round(bool keep, int32_t now) {
    tk_impact_ledger_on_round_reset(ledger_);
    if (keep) sim_.next_round(now); else sim_.clear();
    fired_.clear(); flows_.clear(); fresh_.clear();
    for (int s = 0; s < kSlots; ++s) { sim_.clear_fighter(s); life_[s] = Life{}; }
}
bool Director::set_blood(TkBloodSetting s) {
    TkBloodGateState g;
    tk_impact_ledger_get_blood_gate(ledger_, &g);
    if (g.setting == s) return false;
    tk_impact_ledger_set_blood_gate(ledger_, s, TK_BLOOD_SRC_COMBAT_GATE, s != TK_BLOOD_UNPROVEN);
    if (s == TK_BLOOD_ON) return false;
    sim_.clear();
    tk_impact_ledger_acknowledge_blood_clear(ledger_);
    return true;
}
void Director::set_actor(int s, int character, int costume) {
    Life &l = life_[s];
    if (l.generation && l.character == character && l.costume == costume) return;
    if (l.generation) sim_.clear_fighter(s);
    l = Life{};
    l.character = character; l.costume = costume; l.generation = next_generation_++;
}
bool Director::overlay_loaded(const uint8_t *bytes, size_t available, TkOverlayKind expected) {
    for (int k = TK_OVL_PRACTICE; k <= TK_OVL_KFIR; ++k) {
        if (expected != TK_OVL_NONE && k != expected) continue;
        const TkOverlaySpec *sp = tk_overlay_spec_get((TkOverlayKind)k);
        if (!sp || sp->byte_size > available) continue;
        uint8_t digest[TK_IMPACT_SHA256_BYTES];
        tk_impact_sha256(bytes, sp->byte_size, digest);
        if (tk_overlay_spec_find_by_sha256(digest) != sp) continue;
        TkOverlayOwnership own;
        fired_.clear(); flows_.clear();
        return tk_impact_ledger_on_overlay_load(ledger_, sp->kind, sp->load_va, bytes, sp->byte_size, false, &own) && own.digest_verified;
    }
    return false;
}
void Director::victim_recovered(int s) {
    if (life_[s].generation) tk_impact_ledger_note_victim_recovered(ledger_, life_[s].generation);
}
void Director::rewind(int32_t tick) {
    sim_.rewind(tick);
    tk_impact_ledger_rewind(ledger_, (uint64_t)(uint32_t)tick);
    fired_.clear(); flows_.clear();
}

LimbClass Director::classify_limb(int l) {
    if (l >= 1 && l <= 6) return LimbClass::Leg;
    if (l >= 8 && l <= 13) return LimbClass::Arm;
    if (l == 15 || l == 16 || l == 17) return LimbClass::Weapon;
    return LimbClass::Body;
}
Motion Director::classify_motion(V3 v, V3 facing) {
    const float s = length(v);
    if (s < 1.f) return Motion::Any;
    if (v.y > .58f * s) return Motion::Up;
    if (v.y < -.62f * s) return Motion::Down;
    const V3 f = normalize({facing.x, 0, facing.z}, {1, 0, 0});
    const float along = std::fabs(dot(v, f)), across = std::fabs(dot(v, V3{-f.z, 0, f.x}));
    return across > along * .8f ? Motion::Side : Motion::Any;
}

Decision Director::commit(const TkImpactCandidate &cand, const SprayProfile &p, float severity, int ap, int vp, int beat) {
    Decision d;
    TkImpactEvent ev;
    if (tk_impact_ledger_event_count(ledger_) >= TK_IMPACT_MAX_EVENTS - 1) (void)tk_impact_ledger_compact(ledger_, TK_IMPACT_MAX_EVENTS / 2);
    d.status = tk_impact_ledger_submit(ledger_, &cand, &ev);
    d.profile = p.name;
    d.reason = tk_impact_status_name(d.status);
    if (d.status != TK_IMPACT_COMMITTED) return d;
    /* The ledger's own seed is unique per committed event, so it is the ID. */
    d.event = ev.cosmetic_seed ? ev.cosmetic_seed : 1;
    d.seed = ev.cosmetic_seed;
    Event e;
    e.id = d.event; e.seed = d.seed; e.tick = (int32_t)ev.tick;
    e.attacker = (int8_t)ev.attacker_slot; e.victim = (int8_t)ev.victim_slot;
    e.attacker_part = (int8_t)ap; e.victim_part = (int8_t)vp; e.beat = (uint8_t)beat;
    e.severity = severity;
    e.pos = {ev.position[0], ev.position[1], ev.position[2]};
    e.normal = {ev.normal[0], ev.normal[1], ev.normal[2]};
    e.velocity = {ev.relative_velocity[0], ev.relative_velocity[1], ev.relative_velocity[2]};
    e.profile = p;
    d.committed = sim_.submit(e);
    if (d.committed && fresh_.size() < 64) fresh_.push_back(e);
    committed_ += d.committed;
    return d;
}

static void put(float o[3], V3 v) { o[0] = v.x; o[1] = v.y; o[2] = v.z; }

Decision Director::contact(const Contact &c) {
    Decision d;
    TkImpactCandidate k;
    std::memset(&k, 0, sizeof k);
    k.tick = (uint64_t)(uint32_t)c.tick;
    k.attacker_slot = c.attacker; k.victim_slot = c.victim;
    k.move_id = (uint32_t)std::max(0, c.move); k.move_hit_index = (uint32_t)std::max(0, c.hit_index);
    k.barycentrics[0] = 1;
    k.surface_part = (uint32_t)std::max(0, c.victim_part);
    put(k.position, c.pos); put(k.normal, c.normal); put(k.relative_velocity, c.velocity);
    k.severity = std::min(1.f, std::max(0.f, (float)c.damage / 12.f));
    if (c.kind == ContactKind::Blocked || c.kind == ContactKind::Whiff || c.kind == ContactKind::Unknown) {
        k.contact_kind = c.kind == ContactKind::Blocked ? TK_CONTACT_BLOCKED : c.kind == ContactKind::Whiff ? TK_CONTACT_WHIFF : TK_CONTACT_UNKNOWN;
        d.status = tk_impact_ledger_submit(ledger_, &k, nullptr);
        d.reason = tk_impact_status_name(d.status);
        return d;
    }
    if (c.attacker < 0 || c.attacker >= kSlots || c.victim < 0 || c.victim >= kSlots || c.attacker == c.victim ||
        !life_[c.attacker].generation || !life_[c.victim].generation) { d.reason = "ambiguous owner"; return d; }
    const bool thrown = c.kind == ContactKind::Throw;
    if (!thrown) {
        const MoveInfo *m = profiles_.find_move(c.move);
        if (!m) { d.reason = "unknown move"; return d; }
        if (!c.has_record || crc32(c.record, sizeof c.record) != m->crc) { d.reason = "move record differs"; return d; }
    }
    const int pi = profiles_.select(classify_limb(c.limb), classify_motion(c.velocity, c.normal), c.damage, thrown);
    if (pi < 0) { d.reason = "no profile"; return d; }
    Life &v = life_[c.victim];
    if (v.last_tick != c.tick) { ++v.hurt; v.last_tick = c.tick; }
    k.attacker_lifetime = life_[c.attacker].generation; k.victim_lifetime = v.generation;
    k.hurt_state_generation = v.hurt; k.hurt_state_entered = true;
    k.contact_kind = thrown ? TK_CONTACT_CONFIRMED_THROW : TK_CONTACT_CONFIRMED_HURT;
    k.phase = thrown ? TK_IMPACT_PHASE_THROW_SLAM : c.hit_index ? TK_IMPACT_PHASE_MULTI_HIT_STEP : TK_IMPACT_PHASE_HURT_TRANSITION;
    k.severity = std::max(.05f, k.severity);
    d = commit(k, profiles_.profile(pi), .55f + 1.25f * k.severity, c.attacker_part, c.victim_part, 0);
    if (d.committed && thrown) sim_.slam({c.pos.x, 0, c.pos.z}, .5f, d.event, c.victim);
    return d;
}

namespace {
/* What each kill does to the body, by its two cues. */
struct Force {
    float hard;                        /* how much of it, 1 = as the cue says         */
    float again;                       /* share of a cue in each gush that follows    */
    bool sears = false;                /* fire and current: steam instead of blood    */
    bool sears_after = false;          /* a stab first, then the current              */
    bool apart = false;                /* the whole body bursts                       */
    float lift = 0;                    /* thrown up more than the cue says            */
};
Force force(TkOverlayKind k, size_t cue) {
    static const Force t[][2] = {
        {{1.35f, .34f}, {1.45f, .34f}},                                /* KTOR */
        {{1.50f, .42f}, {1.50f, .30f}},                                /* KJES: jumps on him, every landing bursts */
        {{1.30f, .30f}, {1.45f, .30f}},                                /* KDOC */
        {{1.10f, 0.f, false, true}, {2.50f, .30f, false, false, true}},/* KDOM: the rod, the current, and he bursts */
        {{1.35f, .32f}, {1.45f, .28f}},                                /* KDMN */
        {{1.55f, .36f}, {1.60f, .34f}},                                /* KIMP */
        {{1.45f, .46f, false, false, false, 1.2f}, {1.45f, .46f, false, false, false, 1.0f}},      /* KCAN: bite after bite, over his shoulders */
        {{1.45f, .32f}, {1.65f, .30f}},                                /* KHAF */
        {{1.45f, .32f}, {1.45f, .28f}},                                /* KCNT */
        {{1.50f, .34f}, {1.60f, .34f}},                                /* KAPE */
        {{.22f, 0.f, true}, {1.f, 0.f, true}},                         /* KFIR: the skin seals, what is wet boils */
    };
    const int i = (int)k - (int)TK_OVL_KTOR;
    return i >= 0 && i < 11 && cue < 2 ? t[i][cue] : Force{1.f, .3f};
}
constexpr int kGushTicks = 8, kGushes = 12;
uint64_t stir(uint64_t x) { x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 27; x *= 0x94D049BB133111EBull; return x ^ (x >> 31); }
} // namespace

bool Director::severed(int killer, int victim, int stays, int lost, V3 pos, V3 out, int32_t tick) {
    TkBloodGateState g;
    tk_impact_ledger_get_blood_gate(ledger_, &g);
    if (g.setting != TK_BLOOD_ON || victim < 0 || victim >= kSlots || !life_[victim].generation) return false;
    Event e;
    e.seed = stir(((uint64_t)(uint32_t)tick << 32) ^ ((uint64_t)life_[victim].generation << 12) ^ ((uint64_t)lost << 26) ^ ((uint64_t)stays << 4) ^ (uint64_t)victim ^ (round_epoch() * 0x9E3779B97F4A7C15ull));
    e.id = e.seed ? e.seed : 1; e.tick = tick;
    e.attacker = (int8_t)killer; e.victim = (int8_t)victim; e.victim_part = (int8_t)stays; e.beat = 9; e.severity = 1.2f;
    e.pos = pos; e.normal = normalize(out); e.velocity = e.normal * 4.5f;
    std::snprintf(e.profile.name, sizeof e.profile.name, "severed");
    e.profile.volume_ml = 220; e.profile.drops = 420; e.profile.ribbons = 26; e.profile.speed = 5.4f; e.profile.spread_deg = 24; e.profile.lift = .45f; e.profile.mist = .06f; e.profile.release_ticks = 40; e.profile.accent = .9f;
    if (!sim_.submit(e)) return false;
    e.more = true;                       /* tk_gore_guts.cpp tears the limb itself */
    if (fresh_.size() < 64) fresh_.push_back(e);
    return true;
}

bool Director::act(int beat, int n, int killer, int victim, int kp, int vp, V3 pos, V3 dir, V3 facing, int32_t tick) {
    TkBloodGateState g;
    tk_impact_ledger_get_blood_gate(ledger_, &g);
    if (g.setting != TK_BLOOD_ON || victim < 0 || victim >= kSlots || !life_[victim].generation) return false;
    const GoreBeat &b = kill_book().beat(beat);
    Event e;
    e.seed = stir(((uint64_t)(uint32_t)tick << 32) ^ ((uint64_t)life_[victim].generation << 40) ^ ((uint64_t)(uint32_t)beat << 14) ^ ((uint64_t)(uint32_t)n << 4) ^ (uint64_t)victim ^ (round_epoch() * 0xD6E8FEB86659FD93ull));
    e.tick = tick;
    e.attacker = (int8_t)killer; e.victim = (int8_t)victim; e.attacker_part = (int8_t)kp; e.victim_part = (int8_t)vp;
    e.beat = 8; e.act = (int16_t)beat; e.severity = b.severity; e.more = b.gush;
    e.pos = pos; e.velocity = dir; e.normal = normalize(facing); e.profile = b.spray;
    if (b.blood) { e.id = e.seed ? e.seed : 1; if (!sim_.submit(e)) return false; }
    const bool wet = b.blood && b.spray.sound != (uint8_t)CueType::Steam && !b.gush && b.spray.volume_ml >= 120.f;
    if (b.drench > 0 || wet) sim_.drench(killer, pos, b.drench > 0 ? b.drench : std::min(70.f, b.spray.volume_ml * .12f), e.seed, tick);
    if (wet && !b.on_killer) sim_.drench(victim, pos + normalize(dir) * .45f, std::min(110.f, b.spray.volume_ml * .20f), e.seed ^ 0x77ull, tick);
    if (!b.gush) sim_.say(b.bone, b.flesh, b.heavy, pos, 1.5f * b.severity, e.seed ? e.seed : 1, tick);
    if (fresh_.size() < 64) fresh_.push_back(e);
    return true;
}

bool Director::well(int beat, int n, int slot, V3 pos, V3 dir, int32_t tick) {
    TkBloodGateState g;
    tk_impact_ledger_get_blood_gate(ledger_, &g);
    if (g.setting != TK_BLOOD_ON || slot < 0 || slot >= kSlots || !life_[slot].generation) return false;
    const GoreBeat &b = kill_book().beat(beat);
    Event e;
    e.seed = stir(((uint64_t)(uint32_t)tick << 32) ^ ((uint64_t)life_[slot].generation << 40) ^ ((uint64_t)(uint32_t)beat << 14) ^ ((uint64_t)(uint32_t)n << 4) ^ (uint64_t)slot ^ (round_epoch() * 0xA24BAED4963EE407ull));
    e.tick = tick; e.victim = (int8_t)slot;
    e.beat = 8; e.act = (int16_t)beat; e.severity = b.severity; e.more = b.gush;
    e.pos = pos; e.velocity = dir; e.normal = {0, b.high > 0 ? -1.f : 1.f, 0}; e.profile = b.spray;
    if (n) e.profile.accent *= .35f;                         /* many at once: one is loud */
    if (b.blood) { e.id = e.seed ? e.seed : 1; if (!sim_.submit(e)) return false; }
    if (!n && b.drench > 0) sim_.drench(slot, pos + V3{0, .4f, 0}, b.drench, e.seed, tick);
    if (!n && !b.gush) sim_.say(b.bone, b.flesh, b.heavy, pos, 1.5f * b.severity, e.seed ? e.seed : 1, tick);
    if (fresh_.size() < 64) fresh_.push_back(e);
    return true;
}

const LiquidCue *Director::pose_cue(const FinisherRelease &r) const {
    TkOverlayOwnership own;
    overlay_owner(&own);
    if (!r.overlay_verified || !own.active || !own.digest_verified) return nullptr;
    for (const OverlayCues &o : profiles_.overlays())
        if (o.kind == own.kind)
            for (const LiquidCue &c : o.cues)
                if (c.at_frame >= 0 && r.frame >= c.at_frame && r.frame <= c.at_frame + 8 && std::find(c.variants.begin(), c.variants.end(), r.variant) != c.variants.end()) return &c;
    return nullptr;
}
Decision Director::release(const FinisherRelease &r) {
    Decision d;
    TkOverlayOwnership own;
    overlay_owner(&own);
    if (!r.finisher_active) { d.reason = "no finisher"; return d; }
    if (!r.overlay_verified || !own.active || !own.digest_verified || own.kind == TK_OVL_PRACTICE) { d.status = TK_IMPACT_REJECT_OVERLAY_MISMATCH; d.reason = "overlay not verified"; return d; }
    if (r.killer < 0 || r.killer >= kSlots || r.victim < 0 || r.victim >= kSlots || r.killer == r.victim ||
        !life_[r.killer].generation || !life_[r.victim].generation) { d.reason = "ambiguous owner"; return d; }
    for (const OverlayCues &o : profiles_.overlays()) {
        if (o.kind != own.kind) continue;
        for (size_t i = 0; i < o.cues.size(); ++i) {
            const LiquidCue &c = o.cues[i];
            if (!c.variants.empty() && std::find(c.variants.begin(), c.variants.end(), r.variant) == c.variants.end()) continue;
            if (r.site ? std::find(c.sites.begin(), c.sites.end(), r.site) == c.sites.end() : c.at_frame < 0 || r.frame < c.at_frame || r.frame > c.at_frame + 8) continue;
            if (c.to_frame && (r.frame < c.from_frame || r.frame > c.to_frame)) continue;
            const uint64_t key = (own.overlay_gen << 24) ^ ((uint64_t)life_[r.killer].generation << 12) ^ ((uint64_t)life_[r.victim].generation << 4) ^ i;
            if (std::find(fired_.begin(), fired_.end(), key) != fired_.end()) {
                if (!r.site) continue;
                d.status = TK_IMPACT_REJECT_DUPLICATE; d.reason = "cue already released"; d.profile = c.id; d.committed = false;
                const Force how = force(own.kind, i);
                Flow *w = nullptr;
                for (Flow &q : flows_) if (q.key == key) w = &q;
                const bool gush = w && w->n < kGushes && r.tick >= w->next;      /* the game goes on letting blood: now and then as much as a wound gives in one beat, */
                if (gush) { ++w->n; w->next = r.tick + kGushTicks; }
                if (!gush && (how.sears || how.sears_after)) return d;
                if (gush || fresh_.size() < 48) {                                /* in between only a picture of it, no liquid */
                    const V3 f = normalize({r.facing.x, 0, r.facing.z}, {1, 0, 0}), side{-f.z, 0, f.x};
                    Event e;
                    e.seed = ((uint64_t)(uint32_t)r.tick * 2654435761ull) ^ ((uint64_t)r.site << 21) ^ (uint64_t)i; e.tick = r.tick;
                    e.attacker = (int8_t)r.killer; e.victim = (int8_t)r.victim; e.victim_part = (int8_t)r.victim_part; e.beat = (uint8_t)(i + 1); e.severity = .4f;
                    e.pos = r.pos; e.normal = f; e.velocity = f * c.velocity.z + side * c.velocity.x + V3{0, c.velocity.y, 0}; e.profile = c.spray;
                    if (own.kind == TK_OVL_KCAN) {      /* he sits on him with his back to us: what flies away from him stays hidden behind it. On the console every bite throws it straight up, past his head */
                        e.normal = {0, 1, 0}; e.velocity = side * 2.2f + V3{0, 5.2f, 0} + f * .4f;
                        e.profile.shape = Shape::Rising; e.profile.spread_deg = 13; e.profile.speed = 6.4f;
                    }
                    if (gush) {
                        SprayProfile &p = e.profile;
                        e.seed = stir(e.seed ^ (key << 7)); e.id = e.seed ? e.seed : 1; e.more = true; e.severity = 1.f;
                        p.accent *= .5f; p.release_ticks = 3; p.lift += how.lift;
                        if (how.sears || how.sears_after) { p.shape = Shape::Rising; p.volume_ml = 5; p.drops = 6; p.ribbons = 0; p.speed = 2.6f; p.mist = .3f; p.sound = (uint8_t)CueType::Steam; }
                        else { p.volume_ml *= how.again; p.drops = (uint16_t)((float)p.drops * how.again); p.ribbons = (uint8_t)((float)p.ribbons * how.again + 2.f); if (p.sound != (uint8_t)CueType::Steam) p.sound = 0; }
                        (void)sim_.submit(e);
                    }
                    if (fresh_.size() < 64) fresh_.push_back(e);      /* the liquid never waits for who looks at it */
                }
                return d;
            }
            TkImpactCandidate k;
            std::memset(&k, 0, sizeof k);
            k.tick = (uint64_t)(uint32_t)r.tick;
            k.attacker_slot = r.killer; k.victim_slot = r.victim;
            k.attacker_lifetime = life_[r.killer].generation; k.victim_lifetime = life_[r.victim].generation;
            k.move_id = (uint32_t)std::max(0, r.move); k.move_hit_index = (uint32_t)i;
            k.hurt_state_generation = ++life_[r.victim].hurt; k.hurt_state_entered = true;
            k.contact_kind = TK_CONTACT_CONFIRMED_FINISHER; k.phase = TK_IMPACT_PHASE_FINISHER_BEAT;
            k.expected_overlay_gen = own.overlay_gen;
            k.barycentrics[0] = 1; k.severity = 1; k.stock_blood_seen = true;
            k.surface_part = (uint32_t)std::max(0, r.victim_part);
            const V3 f = normalize({r.facing.x, 0, r.facing.z}, {1, 0, 0}), side{-f.z, 0, f.x};
            const Force how = force(own.kind, i);
            put(k.position, r.pos); put(k.normal, how.apart ? V3{0, 1, 0} : f);      /* a body that bursts wets the walls all round */
            put(k.relative_velocity, f * c.velocity.z + side * c.velocity.x + V3{0, c.velocity.y, 0});
            SprayProfile spray = c.spray;
            spray.lift += how.lift;
            if (how.sears) spray.sound = (uint8_t)CueType::Steam;
            if (how.apart) { spray.shape = Shape::Radial; spray.spread_deg = 120; spray.lift = .5f; spray.volume_ml = 520; spray.drops = 1500; spray.ribbons = 52; spray.speed = 7.4f; }
            d = commit(k, spray, std::min(2.5f, c.severity * how.hard), -1, r.victim_part, (int)i + 1);
            if (d.committed) { fired_.push_back(key); flows_.push_back({key, r.tick + kGushTicks, 0}); }
            return d;
        }
    }
    d.reason = "no verified cue";
    return d;
}

} // namespace tkgore
