/* Part of tk_light_render.cpp: the game's effect sprites (tk_effects_live.h) drawn as what they
 * stand for: burning gas, sparks, lightning, smoke, slime. Each is a card in the room, sorted
 * from far to near into r.fx, which k_spray_fs lays over the picture. They also light the room. */

enum FxCardKind { CARD_FIRE, CARD_BURST, CARD_PUFF, CARD_GLOW, CARD_BOLT, CARD_EMBERS = 6, CARD_KNOT, CARD_RING, CARD_LINK, CARD_BRAID, CARD_WISP, CARD_BAND,
    CARD_ARC, CARD_PILLAR, CARD_SPARK, CARD_FUME = 17, CARD_HELL,      /* tk_light_rite.inc */
    CARD_SMEAR };       /* Keep shader IDs in sync with k_fx_main. */
using tkfx::Is;
float fx_hash(uint32_t v) { v ^= v >> 16; v *= 0x7feb352du; v ^= v >> 15; v *= 0x846ca68bu; v ^= v >> 16; return (float)(v & 0xffffff) / 16777216.f; }
/* How long something is still seen after the game has let go of it, in seconds. */
float fx_fade(Is c) { return c == Is::Fire ? .35f : c == Is::Burst ? .60f : c == Is::Smoke || c == Is::Wisp || c == Is::Blast ? .30f : c == Is::Link || c == Is::Braid ? 0.f : .05f; }

/* A blow that drew blood there just now. The game shows the same sparks for flesh, steel and a guard;
 * the drops of that picture tell which it was. Without blood in the settings it is never flesh. */
bool fx_flesh(uint32_t flip, const V3 &at) {
    const auto f = tkgore::live_frame(flip); int n = 0;
    if (f) for (const tkgore::Drop &d : f->drops) if (d.age < .14f) { const V3 e = d.p - at; if (dot(e, e) < .42f && ++n > 5) return true; }
    return false;
}

void fx_follow(Renderer &r, float t, bool cut) {
    if (cut) r.fx_live.clear();
    const double now = r.last_now;
    const auto b = r.newer ? tkfx::frame(r.newer->flip) : nullptr, a = t >= 0 && r.older ? tkfx::frame(r.older->flip) : nullptr;
    const auto see = [&](const tkfx::Sprite &s, const tkfx::Sprite *was, float k) {
        const Is c = tkfx::is(s);
        if (c == Is::None || (c == Is::Blast && s.blend == 3)) return;      /* the dark half of a blast */
        /* A torch of the room burns in the rig's own gas and lamp. In the Ruins its sprite is 3 to 5, and is() takes it for a body on fire. */
        if (c == Is::Fire) for (int i = 0; i < r.fires; ++i) { const float x = s.at.x - r.torch[i * 3], z = s.at.z - r.torch[i * 3 + 2]; if (x * x + z * z < .09f) return; }
        FxLife *life = nullptr;
        for (FxLife &l : r.fx_live) if (l.rec == s.rec && l.cls == c && !l.taken && (dot(l.at - s.at, l.at - s.at) < 1.2f || now - l.seen < .02)) { life = &l; break; }
        /* the same record with an earlier picture of the burst is a new burst */
        if (life && c == Is::Burst && s.anim + 3 < life->anim) { life->rec = 0; life = nullptr; }
        if (!life) {
            if (r.fx_live.size() >= 160) return;
            r.fx_live.push_back({}); life = &r.fx_live.back();
            life->rec = s.rec; life->cls = c; life->born = now; life->seed = fx_hash(s.rec * 31u + r.frame * 7919u) * 61.f; life->k = c == Is::Fire ? 0.f : 1.f;
            if (c == Is::Burst) {      /* it has no colour of its own: rgb holds the way of the blow. Struck is he whose body is nearest; what struck him is the fastest limb near by of any other, between the last two pictures of the game */
                V3 way{0, 0, 0}; float best = 1e9f; int struck = -1;
                if (r.newer) for (int who = 0; who < kSlots; ++who) if (r.newer->actor[who].live) { const V3 d = r.newer->actor[who].pose[1].t - s.at; if (dot(d, d) < best) { best = dot(d, d); struck = who; } }
                best = .009f;      /* slower than 3 m/s: no telling, any way */
                if (r.older && r.newer) for (int who = 0; who < kSlots; ++who) {
                    const Actor &from = r.older->actor[who], &to = r.newer->actor[who];
                    if (who != struck && from.live && to.live && to.mesh) for (int i = 0; i < std::min(to.mesh->parts, (int)kParts); ++i) {
                        const V3 v = to.pose[i].t - from.pose[i].t, d = to.pose[i].t - s.at; const float far_ = dot(v, v), g = far_ * std::exp(-3.f * dot(d, d));
                        if (g > best && far_ < 1.7f) { best = g; way = normalize(v); }      /* further than that in a thirtieth of a second: put there, not swung */
                    }
                }
                life->rgb[0] = way.x; life->rgb[1] = way.y; life->rgb[2] = way.z;
            }
        }
        if ((c == Is::Burst || c == Is::Blast) && life->wet < 1 && now - life->born < .10 && r.newer && (life->wet > 0 || fx_flesh(r.newer->flip, s.at))) life->wet = life->born == now ? 1.f : std::min(1.f, life->wet + std::max(.01f, r.fx_dt * 18));
        const tkfx::Sprite &f = was ? *was : s;
        const float q = was ? k : 1.f;
        life->taken = true; life->seen = now; life->kind = s.kind; life->anim = s.anim; life->flat = s.flat; life->blend = s.blend;
        life->at = f.at + (s.at - f.at) * q;
        for (int i = 0; i < 2; ++i) life->half[i] = f.half[i] + (s.half[i] - f.half[i]) * q;
        for (int i = 0; i < 3; ++i) { float d = s.turn[i] - f.turn[i]; d -= 6.2831853f * std::round(d / 6.2831853f); life->turn[i] = f.turn[i] + d * q; if (c != Is::Burst) life->rgb[i] = f.rgb[i] + (s.rgb[i] - f.rgb[i]) * q; }
        if (c == Is::Burst) life->age = std::max(life->age, ((float)f.anim + (float)std::max(0, s.anim - f.anim) * q) / 26.f);
        else life->age = (float)(now - life->born);
    };
    for (FxLife &l : r.fx_live) l.taken = false;
    if (b) for (const tkfx::Sprite &s : b->sprites) {
        const tkfx::Sprite *was = nullptr;
        if (a) for (const tkfx::Sprite &q : a->sprites) if (q.rec == s.rec && tkfx::is(q) == tkfx::is(s) && dot(q.at - s.at, q.at - s.at) < 1.f) { was = &q; break; }
        if (a && !was && t < .5f) continue;
        see(s, was, t);
    }
    if (a && t < .5f) for (const tkfx::Sprite &s : a->sprites) {
        bool on = false;
        if (b) for (const tkfx::Sprite &q : b->sprites) if (q.rec == s.rec && tkfx::is(q) == tkfx::is(s) && dot(q.at - s.at, q.at - s.at) < 1.f) { on = true; break; }
        if (!on) see(s, nullptr, 1);
    }
    for (size_t i = 0; i < r.fx_live.size();) {
        FxLife &l = r.fx_live[i];
        const float gone = (float)(now - l.seen), fade = fx_fade(l.cls);
        if (gone > fade) { l = r.fx_live.back(); r.fx_live.pop_back(); continue; }
        if (!l.taken && l.cls == Is::Burst) l.age += r.fx_dt * 1.6f;
        if (l.cls == Is::Fire) l.k += ((l.taken ? 1.f : 0.f) - l.k) * std::min(1.f, r.fx_dt * 9.f); else l.k = 1 - gone / fade;
        ++i;
    }
}

/* Bands of light. One routine of the game draws three things with it: the red beams on the winner, which
 * stay bands; the three spikes of a blow, grey, out of one point; and what a fast limb leaves behind, five
 * in a row, the newest first (0 2 along the limb, 0 1 a tick older). Drawn as they come the last two are flat
 * boards in a lit room: the spikes are streaks of the blow's sparks here, and the trail is a smear. */
enum BandKind { Beam, Spike, Trail };
BandKind fx_band(const tkfx::Band &q) {
    bool red = true, same = true;
    for (int i = 0; i < 4; ++i) { red = red && !q.rgb[i][1] && !q.rgb[i][2]; for (int c = 0; c < 3; ++c) same = same && q.rgb[i][c] == q.rgb[0][0]; }
    const V3 d = q.at[0] - q.at[2]; return red ? Beam : same && dot(d, d) < .0009f ? Spike : Trail;
}
void fx_bands(Renderer &r, const V3 &eye, const V3 &up) {
    const float mix = r.mix >= 0 && r.older ? r.mix : 1.f;
    const auto b = r.newer ? tkfx::frame(r.newer->flip) : nullptr, a = r.older && mix < 1 ? tkfx::frame(r.older->flip) : nullptr;
    const auto len = [](const V3 &v) { return std::sqrt(dot(v, v)); };
    const auto put = [&](const V3 &p, const V3 &x, float w, const V3 &y, float h, FxCardKind c, const float rgb[3], float k, float age, float seed, float soft, float size) {
        if (r.fx_card.size() < 320) r.fx_card.push_back({{p.x, p.y, p.z, (float)c, x.x * w, x.y * w, x.z * w, w, y.x * h, y.y * h, y.z * h, h, rgb[0], rgb[1], rgb[2], k, age, seed, soft, size}, len(p - eye)});
    };
    const auto kind = [](const tkfx::Band &q) { return fx_band(q); };
    const auto beam = [&](const tkfx::Band &q, float k) {      /* between two pictures of the game those of both, each as much as it is near */
        float c[4]; for (int i = 0; i < 4; ++i) c[i] = (float)(q.rgb[i][0] << 16 | q.rgb[i][1] << 8 | q.rgb[i][2]);
        const float over = std::clamp((len(q.at[1] - q.at[0]) - 1.9f) / .6f, 0.f, 1.f);      /* the console leaves out a beam that has grown past this */
        if (r.rite.on && r.rite.brief) k *= 1 - .85f * std::min(1.f, r.rite.charge * 1.5f);      /* leave room for the charge lightning */
        if (over >= 1 || k <= .02f || r.fx_card.size() >= 320) return;
        r.fx_card.push_back({{q.at[0].x, q.at[0].y, q.at[0].z, (float)CARD_BAND, q.at[1].x, q.at[1].y, q.at[1].z, c[0], q.at[2].x, q.at[2].y, q.at[2].z, c[1], q.at[3].x, q.at[3].y, q.at[3].z, c[2], c[3], k * (1 - over), .12f, 0}, len((q.at[0] + q.at[1] + q.at[2] + q.at[3]) * .25f - eye)});
    };
    if (a) for (const tkfx::Band &q : a->bands) if (kind(q) == Beam) beam(q, 1 - mix);
    if (b) for (size_t i = 0; i < b->bands.size();) {
        const tkfx::Band &q = b->bands[i]; const BandKind what = kind(q);
        if (what == Beam) { beam(q, mix); ++i; continue; }
        if (what == Spike) {
            ++i;
            const V3 root = (q.at[0] + q.at[2]) * .5f, to = (q.at[1] + q.at[3]) * .5f - root; const float l1 = len(to); if (l1 < .05f) continue;
            V3 from{0, 0, 0}; float was = q.rgb[0][0];
            if (a) for (const tkfx::Band &o : a->bands) if (kind(o) == Spike && len((o.at[0] + o.at[2]) * .5f - root) < .03f) { const V3 d = (o.at[1] + o.at[3]) * .5f - (o.at[0] + o.at[2]) * .5f; if (dot(d, to) > .8f * len(d) * l1) { from = d; was = o.rgb[0][0]; break; } }
            float wet = 0; for (const FxLife &f : r.fx_live) if (f.cls == Is::Burst && len(f.at - root) < .5f) wet = std::max(wet, f.wet);
            const V3 tip = from + (to - from) * mix; const float l = len(tip), k = (was + (q.rgb[0][0] - was) * mix) / 96.f * std::clamp((2.3f - l) / 1.2f, 0.f, 1.f) * (1 - .55f * wet);
            if (l < .05f || k <= .01f) continue;
            const V3 x = tip * (1 / l), m = root + tip * .72f, e = normalize(eye - m), y = normalize(cross(e, x), up); const float half = l * .28f * (1 - .4f * wet), heat[3] = {.45f + .55f * k, half, 0}, w = .0075f - .0030f * wet;
            put(m + e * .10f, x, half + w * 5, y, w * 5, CARD_SPARK, heat, k * 1.6f, 0, 0, .15f, w);
            continue;
        }
        size_t n = 1; while (i + n < b->bands.size() && n < 5 && kind(b->bands[i + n]) == Trail && len(b->bands[i + n].at[0] - b->bands[i + n - 1].at[1]) < .002f && len(b->bands[i + n].at[2] - b->bands[i + n - 1].at[3]) < .002f) ++n;
        const auto edge = [&](int k, int side) { k = std::clamp(k, 0, (int)n); return k < (int)n ? b->bands[i + (size_t)k].at[side * 2] : b->bands[i + n - 1].at[side * 2 + 1]; };
        /* Only the last three ticks, and only what was swung: how far it went in each tick, less with age. */
        float gone[4] = {}, all = 0;
        for (int k = 0; k < 3; ++k) { const float d = std::max(len(edge(k, 0) - edge(k + 1, 0)), len(edge(k, 1) - edge(k + 1, 1))), old = std::max(0.f, 1 - ((float)k + mix) / 3.3f); all += std::max(0.f, d - .07f) * (d < 1.3f) * old; gone[k + 1] = gone[k] + d; }      /* further in a tick: put there, not swung */
        const float k = std::clamp((all - .06f) / .34f, 0.f, 1.f);
        if (k > .01f && gone[3] > .05f) {
            const auto at = [&](float t, int side) {      /* a curve through the places it has been */
                const int s = std::min(2, (int)t); const float f = t - (float)s; const V3 p0 = edge(s - 1, side), p1 = edge(s, side), p2 = edge(s + 1, side), p3 = edge(s + 2, side);
                return (p1 * 2.f + (p2 - p0) * f + (p0 * 2.f - p1 * 5.f + p2 * 4.f - p3) * (f * f) + (p1 * 3.f - p0 - p2 * 3.f + p3) * (f * f * f)) * .5f;
            };
            const auto level = [&](float t) { const int s = std::min(2, (int)t); const float u = (gone[s] + (gone[s + 1] - gone[s]) * (t - (float)s)) / gone[3]; return (1 - u) * (1 - u) * std::min(1.f, .15f + u * 7); };
            const float rgb = (float)(q.rgb[0][0] << 16 | q.rgb[0][1] << 8 | q.rgb[0][2]), first = 1 - mix, seed = (float)(i % 7) * 3.7f;      /* it begins where the limb is now, between the last two */
            for (int s = 0; s < 9 && r.fx_card.size() < 320; ++s) {
                const float t0 = first + (3 - first) * (float)s / 9, t1 = first + (3 - first) * (float)(s + 1) / 9; const V3 p0 = at(t0, 0), p1 = at(t1, 0), p2 = at(t0, 1), p3 = at(t1, 1);
                r.fx_card.push_back({{p0.x, p0.y, p0.z, (float)CARD_SMEAR, p1.x, p1.y, p1.z, level(t0) * k, p2.x, p2.y, p2.z, level(t1) * k, p3.x, p3.y, p3.z, rgb, 0, seed, .10f, 0}, len((p0 + p1 + p2 + p3) * .25f - eye)});
            }
        }
        i += n;
    }
}

/* Cards for this picture, and up to three lamps. */
struct FxLamp { V3 at{0, 0, 0}; float rgb[3] = {}, power = 0, radius = .1f; };
int fx_build(Renderer &r, bool calm, FxLamp out[3]) {
    r.fx_card.clear();
    const V3 eye{r.eye[0], r.eye[1], r.eye[2]}, right = normalize(V3{r.cam[0], r.cam[3], r.cam[6]}), up_ = normalize(V3{r.cam[1], r.cam[4], r.cam[7]}), up{0, 1, 0};      /* r.cam holds the camera's sides in its columns */
    const double now = r.last_now;
    const auto card = [&](FxCardKind c, V3 p, const V3 &x, float w, const V3 &y, float h, const float rgb[3], float k, float age, float seed, float soft, float size) {
        if (calm && (c == CARD_BOLT || c == CARD_KNOT)) k *= .1f;      /* new every few hundredths of a second */
        if (r.fx_card.size() >= 320 || k <= .004f) return;
        const V3 e = p - eye; const float far_ = std::sqrt(dot(e, e));
        if (far_ < .35f) return;
        const bool solid = c == CARD_LINK || c == CARD_BRAID;      /* the shader needs their axes, and turns the card itself */
        const float a = solid ? 1.f : w, b = solid ? 1.f : h;
        r.fx_card.push_back({{p.x, p.y, p.z, (float)c, x.x * a, x.y * a, x.z * a, w, y.x * b, y.y * b, y.z * b, h, rgb[0], rgb[1], rgb[2], k, age, seed, soft, size}, far_});
    };
    const float white[3] = {1, 1, 1}, soot[3] = {.060f, .052f, .046f}, spark[3] = {.30f, .46f, 1.f}, blood_[3] = {1.f, .10f, .05f};
    FxLamp &fire = out[0], &flash = out[1], &bolt = out[2];
    const auto add = [](FxLamp &l, const V3 &p, const float c[3], float k) { l.at = l.at + p * k; for (int i = 0; i < 3; ++i) l.rgb[i] += c[i] * k; l.power += k; };
    const auto thread = [&](const V3 &p, const V3 &q, const float c[3], float k, float seed) {
        const V3 d = q - p; const float len = std::sqrt(dot(d, d)); if (len < .04f) return;
        const V3 m = (p + q) * .5f, x = d * (1 / len), e = normalize(eye - m), y = normalize(cross(e, x), up);
        card(CARD_BOLT, m + e * .10f, x, len * .5f * 1.1f, y, std::max(.10f, len * .22f), c, k, 0, seed, .15f, len * .5f);
    };
    V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f}; float burns = 0, sharp = 0; int smoke = 0;
    int crowd = 0; for (const FxLife &l : r.fx_live) crowd += l.cls == Is::Fire && std::fabs(l.half[1]) > .25f;
    const float thin = crowd > 3 ? std::pow(3.f / (float)crowd, .45f) : 1.f;      /* many flames in one place: each lets more through */
    std::vector<const FxLife *> &chain = r.fx_chain; chain.clear();
    for (const FxLife &l : r.fx_live) {
        const V3 e = normalize(eye - l.at), side = normalize(V3{e.z, 0, -e.x}, right);
        /* The game sizes and turns what faces the camera in its own pixels, .625 as wide as they are high. A fire is measured as it comes. */
        const float s = std::sin(l.turn[2]), q = std::cos(l.turn[2]), px = l.flat || l.cls == Is::Fire ? 1.f : .625f, nx = std::sqrt(px * px * q * q + s * s), ny = std::sqrt(px * px * s * s + q * q);
        const float w = std::fabs(l.half[0]) * nx, h = std::fabs(l.half[1]) * ny, R = (w + h) * .5f;
        const V3 x = right * (px * q / nx) + up_ * (s / nx), y = up_ * (px * q / nx) - right * (s / nx);
        const float dim = calm ? .2f : 1.f;                   /* "Reduce flashes": stars and lightning, not their lamps alone */
        if ((r.rite.earning || (r.rite.on && r.rite.brief)) && (l.cls == Is::Bolt || l.cls == Is::Glow || l.cls == Is::Shock || l.cls == Is::Smoke)) continue;      /* the kill move's moment has its own (tk_light_rite.inc) */
        switch (l.cls) {
        case Is::Fire: {
            V3 foot = l.at - up * (h * .84f) + e * .10f; if (l.at.y > 0 && foot.y < .01f) foot.y = .01f;
            const float H = h * 1.95f;                         /* the card holds the whole flame */
            const bool body = h > .25f;                        /* who burns stays to be seen: the fire stands behind him, and only licks over his front */
            if (body) card(CARD_FIRE, foot - e * .36f + up * H, side, std::max(w * 1.9f, H * .62f), up, H, white, l.k * thin, (float)(now - l.born), l.seed + 5.3f, .10f, h);
            card(CARD_FIRE, foot + up * (body ? H * .80f : H), side, std::max(w * 1.9f, H * .62f) * (body ? .85f : 1.f), up, body ? H * .80f : H, white, l.k * (body ? thin * .42f : 1.f), (float)(now - l.born), l.seed, body ? .10f : .22f, body ? h * .80f : h);
            add(fire, l.at + up * (h * .5f), white, w * h * l.k * 4);
            lo = V3{std::min(lo.x, l.at.x - w), std::min(lo.y, foot.y), std::min(lo.z, l.at.z - w)}; hi = V3{std::max(hi.x, l.at.x + w), std::max(hi.y, l.at.y + h), std::max(hi.z, l.at.z + w)}; burns += w * h * l.k;
            if (h > .3f && smoke < 6) {
                ++smoke;
                const double c = (now - l.born) * (.38 + .1 * fx_hash((uint32_t)(l.seed * 977))) + l.seed; const float ph = (float)(c - std::floor(c)), z = l.seed + (float)std::fmod(std::floor(c), 97.0) * 1.7f, S = h * (.50f + .95f * ph);
                const V3 p = l.at + up * (h * (1.4f + 2.6f * ph)) + right * (.35f * h * (fx_hash((uint32_t)(z * 613)) - .5f) * (1 + 2 * ph)) + V3{.25f * ph, 0, .1f * ph};
                const float g = S * .75f; card(CARD_PUFF, p, right, g * 1.25f, up_, g * 1.25f, soot, l.k * .50f * std::sin(3.1416f * std::sqrt(ph)), .25f + .6f * ph, z, .35f, g);
            }
            break; }
        case Is::Burst: {
            /* On flesh it is a short white-hot core, a third as large and as long: what is to be seen there is the blood, and the core throws its light on it. */
            const float S = std::max(.20f, R * 1.28f) * (1 - .62f * l.wet), to[3] = {dot(V3{l.rgb[0], l.rgb[1], l.rgb[2]}, right), dot(V3{l.rgb[0], l.rgb[1], l.rgb[2]}, up_), l.wet};      /* the shader throws the sparks that way */
            card(CARD_BURST, l.at + e * .34f, right, S * 1.55f, up_, S * 1.55f, to, l.k * dim, l.age * (1 + 2 * l.wet), l.seed, .25f, S);      /* before the bodies: at .16 their skin hid the star */
            const float c[3] = {1.f, .50f + .22f * l.wet, .17f + .27f * l.wet}; add(flash, l.at + e * (.36f - .10f * l.wet), c, std::exp(-l.age * l.age * (110.f + 150.f * l.wet)) * l.k * (1 + .9f * l.wet)); sharp = std::max(sharp, l.wet);
            break; }
        case Is::Smoke: {
            const bool black = l.blend == 3; const float n = std::min(1.f, (l.rgb[0] + l.rgb[1] + l.rgb[2]) / 3 * .75f), grey[3] = {black ? .055f : .52f, black ? .048f : .52f, black ? .043f : .55f};
            card(CARD_PUFF, l.at + (l.flat ? up * (R * .25f) : V3{0, 0, 0}), right, R * 1.5f, up_, R * 1.5f, grey, (black ? .62f : .34f) * n * l.k, .10f + .55f * (1 - n), l.seed, .3f, R * 1.2f);
            break; }
        case Is::Wisp: { const float n = std::min(1.f, (l.rgb[0] + l.rgb[1] + l.rgb[2]) / 3 * 1.6f); card(CARD_WISP, l.at + e * .02f, right, R * 1.1f, up_, R * 1.1f, white, .55f * n * l.k, .2f + .5f * (1 - n), l.seed, .25f, R * .9f); break; }
        case Is::Blast: {        /* it leaves a mouth along its longer side */
            const float top = std::max(.2f, std::max(l.rgb[0], std::max(l.rgb[1], l.rgb[2]))), c[3] = {.62f * l.rgb[0] / top, .62f * l.rgb[1] / top, .62f * l.rgb[2] / top};
            card(CARD_PUFF, l.at + e * .1f, x, w * 1.35f, y, h * 1.9f, c, .8f * std::min(1.f, top) * l.k * (1 - .72f * l.wet), std::min(.8f, .1f + l.age * 1.2f), l.seed, .25f, h * 1.5f);
            break; }
        case Is::Glow: { const float S = std::max(.08f, R); card(CARD_KNOT, l.at + e * .12f, right, S, up_, S, spark, l.k * dim, l.age, l.seed, .15f, S); add(bolt, l.at + e * .1f, spark, S * 1.4f * l.k); break; }
        case Is::Shock: {
            const float n = std::min(1.f, l.rgb[2] * 1.7f), S = .07f + R * .26f; card(CARD_KNOT, l.at + e * .16f, right, S, up_, S, spark, .6f * n * l.k * dim, l.age, l.seed, .2f, S); add(bolt, l.at + e * .2f, spark, .20f * n * l.k);
            for (const FxLife &o : r.fx_live) if (&o > &l && o.cls == Is::Shock) { const V3 d = o.at - l.at; if (dot(d, d) < 1.1f && fx_hash((uint32_t)(l.seed * 911 + o.seed * 313) + (uint32_t)(std::fmod(now, 512.0) * 13) * 7u) > .52f) thread(l.at, o.at, spark, .5f * n * dim, l.seed + o.seed); }
            break; }
        case Is::Bolt: { const float *c = l.kind == 72 ? blood_ : spark; card(CARD_BOLT, l.at + e * .12f, x, w * 1.1f, y, std::max(h, w * .35f), c, l.k * dim, l.age, l.seed, .15f, w); add(bolt, l.at + e * .1f, c, w * .9f * l.k); break; }
        case Is::Ring: {
            const bool wall = l.flat && std::fabs(l.turn[0]) < .8f; const float c[3] = {.62f * l.rgb[0], .66f * l.rgb[1], .74f * l.rgb[2]};      /* it lies where the body struck: on the floor or on a wall */
            card(CARD_RING, l.at + up * (l.flat ? .02f : 0.f), !l.flat ? right : wall ? V3{std::cos(l.turn[1]), 0, std::sin(l.turn[1])} : V3{1, 0, 0}, R * 1.2f, !l.flat ? up_ : wall ? up : V3{0, 0, 1}, R * 1.2f, c, .75f * l.k, std::min(1.f, l.age * 2.5f), l.seed, .1f, R); break; }
        case Is::Link: case Is::Braid: chain.push_back(&l); break;
        default: break;
        }
    }
    /* A chain hangs from piece to piece: two links each, every other one on edge. */
    std::sort(chain.begin(), chain.end(), [](const FxLife *a, const FxLife *b) { return a->rec < b->rec; });
    for (size_t i = 0; i < chain.size(); ++i) {
        const FxLife &l = *chain[i]; const float reach = l.half[1] * 2.6f;
        const auto near_ = [&](size_t j) { if (j >= chain.size() || chain[j]->cls != l.cls || chain[j]->rec > l.rec + 0x1A0 || l.rec > chain[j]->rec + 0x1A0) return false; const V3 d = chain[j]->at - l.at; return dot(d, d) < reach * reach && dot(d, d) > 1e-6f; };
        const V3 e = normalize(eye - l.at); const float s = std::sin(l.turn[2]), q = std::cos(l.turn[2]);
        V3 y = up_ * q - right * s;
        const bool a = i > 0 && near_(i - 1), b = near_(i + 1);
        if (a || b) y = normalize((b ? chain[i + 1]->at : l.at) - (a ? chain[i - 1]->at : l.at), y);
        const V3 x = normalize(cross(y, e), right), z = cross(x, y); const float h = std::fabs(l.half[1]);
        const float steel[3] = {.42f, .40f, .38f}, black[3] = {.020f, .019f, .026f}, red[3] = {.42f, .13f, .035f};
        if (l.cls == Is::Link) {
            const V3 u = normalize(x * .92f + z * .39f), v = normalize(z * .92f - x * .39f);
            card(CARD_LINK, l.at + y * (h * .5f), u, h * .74f, y, h * .74f, steel, 1, 0, (float)(i * 2), .02f, h * .74f);
            card(CARD_LINK, l.at - y * (h * .5f), v, h * .74f, y, h * .74f, steel, 1, 0, (float)(i * 2 + 1), .02f, h * .74f);
        } else card(CARD_BRAID, l.at, x, h * 1.25f, y, h * 1.25f, l.kind == 37 ? black : red, 1, 0, (float)i, .02f, h * 1.25f);
    }
    if (burns > .02f) {        /* what the heat carries off */
        const V3 m = (lo + hi) * .5f; const float w = std::max(.45f, std::sqrt((hi.x - lo.x) * (hi.x - lo.x) + (hi.z - lo.z) * (hi.z - lo.z)) * .5f), H = 1.15f + .5f * (hi.y - lo.y);
        const V3 e = normalize(eye - m), side = normalize(V3{e.z, 0, -e.x}, right);
        card(CARD_EMBERS, V3{m.x, lo.y + H, m.z} + e * .2f, side, w + .5f, up, H, white, std::min(1.f, burns * 10.f), 0, 3.7f, .1f, w);
    }
    fx_bands(r, eye, up);
    rite_cards(r, calm);
    std::sort(r.fx_card.begin(), r.fx_card.end(), [](const FxCard &a, const FxCard &b) { return a.far_ > b.far_; });
    int n = 0;
    const float t = calm ? 0.f : (float)std::fmod(now - r.started, 512.0);
    for (int i = 0; i < 3; ++i) if (FxLamp &l = out[i]; l.power > .003f) {
        l.at = l.at * (1.f / l.power); float top = 1e-3f; for (float c : l.rgb) top = std::max(top, c); for (float &c : l.rgb) c /= top;
        if (i == 0) {
            const float size = l.power; const float c[3] = {1.f, .42f, .115f}; std::copy(c, c + 3, l.rgb);
            l.power = std::min(17.f, 10.5f * std::pow(size, .45f)) * (.86f + .10f * std::sin(t * 11.7f) + .08f * std::sin(t * 19.3f + 1.3f) + .05f * std::sin(t * 31.f)); l.radius = std::min(.42f, .14f + .22f * size);
            l.at = l.at + V3{.05f * std::sin(t * 7.3f), .06f * std::sin(t * 9.1f + 1), .05f * std::sin(t * 6.1f + 2)};
        } else if (i == 1) { l.power = std::min(3.6f + 2.6f * sharp, 3.f * l.power) * (calm ? .2f : 1.f); l.radius = .06f - .035f * sharp; }      /* on the two who are in it: stronger, and the wall behind them turns khaki */
        else { const float f = calm ? .2f : .80f + .20f * fx_hash((uint32_t)(t * 24.f) + 77u); l.power = std::min(4.5f, 2.7f * std::sqrt(l.power)) * f; l.radius = .10f; }
        ++n;
    } else l.power = 0;
    return n;
}

/* Draws the cards into r.fx. The caller has bound the rays and lamps of p. */
void fx_draw(Renderer &r, Prog &p, const Rig &rig) {
    Gl &g = r.gl;
    std::vector<float> &v = r.fx_sent; v.clear();
    for (const FxCard &c : r.fx_card) v.insert(v.end(), c.v, c.v + 20);
    g.BindBuffer(SSBO, r.b_fx);
    const size_t fx_bytes = v.size() * 4;
    if (fx_bytes > r.cap_fx || r.cap_fx == 0) {
        r.cap_fx = std::max<size_t>(fx_bytes + 4096, 4096);
        g.BufferData(SSBO, (ptrdiff_t)r.cap_fx, nullptr, 0x88E8);
    }
    if (fx_bytes) g.BufferSubData(SSBO, 0, (ptrdiff_t)fx_bytes, v.data());
    g.BindBufferBase(SSBO, 5, r.b_fx);
    sampler(r, p, "u_z", 1, r.g_z.id); sampler(r, p, "u_expo", 10, r.expo.id); u2(r, p, "u_look", rig.exposure, rig.adapt);
    flames(r, p, rig, 11, 9.f);
    const float zero[4] = {}; into(r, r.fx_t); g.ClearBufferfv(COLORBUF, 0, zero);
    g.Enable(0x0BE2); g.BlendFuncSeparate(1, 0x0303, 1, 0x0303);
    g.DrawArrays(4, 0, (GLsizei)(r.fx_card.size() * 6));
    g.Disable(0x0BE2);      /* whoever blends says how: the gore pass before this leaves its own way behind, too */
}
