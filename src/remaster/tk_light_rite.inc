/* Part of tk_light_render.cpp: the moment a fighter earns the kill move (Rite in tk_light_live.h). The torches gutter, the
 * floor round him cracks and glows, his heart beats in it; then fire and lightning stand round him, and he keeps an ember
 * of it for as long as he may strike. Everything goes by the game's own tick, so a rewound match shows the same again. */

constexpr float kShortEnd = 150;                   /* ticks of the moment of a short kill, which breaks loose at once */
constexpr float kBurst = 161, kRiteEnd = 336;      /* ticks of the moment: where the game lets the lightning go, where it hands the fight back */

float ease(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.f, 1.f); return t * t * (3 - 2 * t); }
/* What each of the eleven burns with beside the red they share. */
const float *rite_hue(int who) {
    static const float c[11][3] = {{.52f, .60f, 1.f}, {.25f, .85f, 1.f}, {.42f, 1.f, .22f}, {1.f, .16f, .50f}, {.66f, .18f, 1.f}, {1.f, .34f, .06f}, {.95f, .85f, .20f}, {1.f, .72f, .36f}, {1.f, .24f, .85f}, {1.f, .30f, .10f}, {1.f, .46f, .07f}};
    return c[who >= 0 && who < 11 ? who : 9];
}

/* Where the moment stands in this picture. */
void rite_now(Renderer &r, bool calm, float dt, bool cut) {
    RiteNow &o = r.rite; const RiteNow was = o; o = {};
    if (!r.newer) return;
    const Rite &b = r.newer->rite;
    const auto clock = [](const Rite &q) { return q.is == Rite::Earning ? (float)q.tick : (q.brief ? kShortEnd : kRiteEnd) + (float)q.since; };
    float T = clock(b), stay = b.is == Rite::Killing ? 1 - ease(0, 14, b.tick) : b.is == Rite::None ? 0.f : 1.f;
    if (r.mix >= 0 && r.older && r.older->rite.is != Rite::None && r.older->rite.slot == b.slot && r.older->rite.brief == b.brief) if (const float a = clock(r.older->rite); a <= T && T - a < 6) T = a + (T - a) * r.mix;
    const bool enhanced = tkgore::live_wanted();
    if (b.is == Rite::None || (b.brief && !enhanced) || stay <= 0 || b.slot < 0 || !r.body_[b.slot].live || !r.newer->actor[b.slot].mesh) {      /* lost: it goes out, it is not cut off */
        if (!cut && was.on && was.armed > .01f) { o = was; o.dread = o.heat = o.column = o.glow = o.dim = o.wave_k = o.flash = o.charge = 0; o.armed = was.armed * std::exp(-dt * 7); o.rim = o.armed; }
        return;
    }
    const Actor &who = r.newer->actor[b.slot];
    const Body &body = r.body_[b.slot];
    o.on = true; o.slot = b.slot; o.T = T; o.t = T / 30; o.earning = b.is == Rite::Earning; std::memcpy(o.hue, rite_hue(who.mesh->who), sizeof o.hue); o.who = who.mesh->who;
    o.at = b.at; o.him = b.at; o.top = 1.75f;
    { V3 s{0, 0, 0}; int n = 0; float high = 0; for (size_t i = 0; i < body.p.size(); i += 31) { const unsigned part = body.mesh->tris[i / 3].part; if (part < 32 && (who.hidden >> part & 1u)) continue; s = s + body.p[i]; high = std::max(high, body.p[i].y); ++n; } if (n) { o.him = {s.x / (float)n, 0, s.z / (float)n}; o.top = high; } }
    if (o.earning && T < 0x30) o.at = o.him;
    o.brief = b.brief;
    if (b.brief) {                            /* a short charge of light, without a blood pool */
        const float in = ease(0, 5, T), out = 1 - ease(112, 156, T), p = T * .050f, f = p - std::floor(p), beat = std::exp(-f * f * 60) + std::exp(-(1 - f) * (1 - f) * 400);
        o.at = b.is == Rite::Earning ? o.him : b.at; o.boom = T / 30;
        o.beat = calm ? .4f : std::min(1.f, beat);
        o.charge = out * stay; o.dread = in * out * stay * .8f; o.heat = in * (1 - ease(96, 176, T)) * (.52f + .18f * o.beat) * stay; o.reach = .3f + 1.25f * (1 - std::exp(-o.boom * 4));
        o.wave = .2f + 3.4f * (1 - std::exp(-o.boom * 2.2f)); o.wave_k = std::max(0.f, 1 - o.boom / .8f) * .7f * stay; o.wave_k *= o.wave_k;
        o.flash = calm ? 0 : .35f * std::exp(-o.boom * 10) * stay; o.armed = ease(110, 150, T) * stay;
        o.rim = std::max(.75f * in * out * stay, .80f * o.armed * (.45f + .55f * o.beat)); o.glow = .45f * o.dread; o.dim = .62f * in * out * stay;
        return;
    }
    /* the heart: from one beat in 1.2 seconds to two in one */
    const float x = std::clamp(T - 20, 0.f, 330.f), beats = x < 141 ? x * (.026f + x * .00015f) : 141 * (.026f + 141 * .00015f) + (x - 141) * .040f, f = beats - std::floor(beats), beat = std::exp(-f * f * 90) + (f > .2f ? .62f * std::exp(-(f - .26f) * (f - .26f) * 170) : 0) + std::exp(-(1 - f) * (1 - f) * 700);
    o.beat = calm ? .35f + .10f * std::sin(beats * 6.2832f) : std::min(1.f, beat);
    const float gone = T - kRiteEnd, after = 1 - ease(-62, 70, gone);
    o.boom = (T - kBurst) / 30;                 /* seconds since it broke loose */
    const float up = .30f * ease(10, 44, T) + .70f * ease(40, 150, T), hold = 1 - .80f * ease(147, 157, T) * (1 - ease(kBurst - 1, kBurst + 1, T));      /* it draws breath before it comes */
    o.dread = up * after * stay;
    const float hot = o.boom < 0 ? std::pow(up, 1.35f) * (.56f + .34f * o.beat) * hold : (.74f + .12f * o.beat) * (1 - .60f * ease(258, 330, T));
    o.heat = hot * after * stay;
    o.reach = o.boom < 0 ? .25f + 2.1f * std::pow(up, 1.4f) : 2.35f + 1.9f * (1 - std::exp(-o.boom * 5.5f));
    o.column = o.boom < 0 ? 0 : std::min(1.f, .25f + o.boom * 9) * (1 - ease(240, 292, T)) * (1 + (calm ? .15f : .55f) * std::exp(-o.boom * 5)) * stay;
    o.flash = o.boom < 0 || calm ? 0 : std::exp(-o.boom * 9) * stay;
    o.wave = o.boom < 0 ? 0 : .3f + 8.5f * (1 - std::exp(-o.boom * 1.55f)); o.wave_k = o.boom < 0 ? 0 : std::max(0.f, 1 - o.boom / 1.05f) * stay; o.wave_k *= o.wave_k;
    o.armed = (o.earning ? ease(285, 330, T) : 1.f) * stay;
    o.rim = std::max(o.dread * (o.boom < 0 ? (.45f + .55f * up) * hold * (.62f + .38f * o.beat) : 1.f * (1 - .55f * ease(258, 330, T))), .90f * o.armed * (.50f + .50f * o.beat));
    o.glow = std::max(.62f * o.dread * hold, std::min(1.f, o.column)) * stay;
    /* the room steps back while it gathers, and comes again when it is over */
    o.dim = o.boom < 0 ? ease(10, 90, T) * (.80f + .12f * (1 - hold)) : std::max(.45f * (1 - ease(270, 345, T)), .92f * std::exp(-o.boom * 1.4f));
    o.dim *= stay;
}
/* How much of its fire a torch keeps. */
float gutter(const Renderer &r, int i, bool calm) {
    const RiteNow &o = r.rite; if (o.dim <= 0) return 1;
    const float t = o.t * 2.6f + (float)i * 7.3f, n = std::sin(t * 2.1f) * .5f + std::sin(t * 5.3f + 1) * .3f + std::sin(t * 11.9f + 2) * .2f;
    return std::clamp(1 - o.dim * (.88f + (calm ? 0.f : .14f * n)) + (calm ? 0.f : .35f * o.flash), .04f, 1.4f);
}

/* Return strokes share the same channel as the first discharge. Use the
 * presentation clock so extra renders cannot create more strikes. */
static float rite_strike(const RiteNow &o) {
    if (!o.earning) return 0;
    const float age = o.T - (o.brief ? 2.f : o.T < 288 ? kBurst : 288.f);
    if (age < 0 || age >= 15) return 0;
    return std::exp(-age * .38f) + .65f * std::exp(-std::abs(age - 4.f) * .8f)
         + .35f * std::exp(-std::abs(age - 9.f) * .9f);
}

/* Its lamps: they cast the shadows of his legs over the floor and his own on the walls. */
template <class Lamp> void rite_lamps(const Renderer &r, bool calm, Lamp &&lamp) {
    const RiteNow &o = r.rite; if (!o.on) return;
    const V3 eye{r.eye[0], 0, r.eye[2]}, away = normalize(o.him - eye, V3{0, 0, 1}), side{away.z, 0, -away.x};
    const float red[3] = {1.f, .095f, .030f}, t = o.t;
    const auto put = [&](const V3 &p, float radius, const float *c, float k, float reach, float haze) { if (k > .03f) lamp(Light{p, radius, {c[0], c[1], c[2]}, haze, V3{0, -1, 0}, -2, 0, reach, 1.f, Flicker::Steady}, k); };
    const float low = o.boom < 0 ? o.heat * 7.5f : o.heat * 3.6f;
    for (int i = 0; i < 2; ++i) {            /* out of the cracks, left and right of his feet, slowly going round */
        const float a = t * .42f + 3.1416f * (float)i + .8f, d = .42f + .22f * o.reach;
        put(o.at + V3{std::cos(a) * d, .16f, std::sin(a) * d}, .16f, red, low, 7.f, 1.2f);
    }
    float mixed[3]; for (int i = 0; i < 3; ++i) mixed[i] = red[i] + (o.hue[i] - red[i]) * .15f;
    const float shake = calm ? 0.f : 1.f, n = std::sin(t * 23) * .5f + std::sin(t * 41 + 1) * .5f;
    put(o.him + away * .75f + side * (.10f * n * shake) + V3{0, 1.55f + .25f * std::sin(t * 9) * shake, 0}, .26f, mixed, o.column * (8.2f + 1.3f * n * shake), 10.f, 1.3f);
    const float strike = calm ? 0.f : rite_strike(o);
    if (strike > .03f) {
        const float white[3] = {.68f, .76f, 1.f};
        put(o.him + away * .52f + V3{0, .42f, 0}, .18f, white, strike * (o.brief ? 3.f : 7.f), 4.f, .4f);
    } else if (o.column > .05f && !calm) {          /* where the lightning walks */
        const int step = (int)std::floor(o.T / 4); const float a = fx_hash((uint32_t)step * 271u + 9u) * 6.2832f, d = .9f + 1.2f * fx_hash((uint32_t)step * 97u + 3u), f = o.T / 4 - (float)step;
        put(o.him + V3{std::cos(a) * d, .22f, std::sin(a) * d}, .05f, o.hue, 5.f * std::min(1.f, o.column) * (1 - f) * (.4f + .6f * fx_hash((uint32_t)step * 31u)), 5.f, .8f);
    }
    if (o.flash > .02f) { const float white[3] = {1.f, .40f, .24f}; put(o.him + away * .5f + V3{0, .9f, 0}, .30f, white, 22 * o.flash, 10.4f, .8f); }
    if (o.armed > 0) put(o.him + V3{0, .30f, 0} + away * .30f, .16f, red, 5.5f * o.armed * (.50f + .50f * o.beat) * (1 - o.heat), 3.2f, .4f);
}

/* Its uniforms, for every program that asks for them (k_rite). */
void rite_to(Renderer &r, Prog &p) {
    const RiteNow &o = r.rite;
    u4(r, p, "u_rite", o.at.x, o.at.z, o.on ? o.reach : 0.f, o.on ? o.heat : 0.f); u4(r, p, "u_him", o.him.x, o.him.z, o.on ? o.column : 0.f, 3.5f);
    u4(r, p, "u_wave", o.on ? o.wave : 0.f, o.on ? o.wave_k : 0.f, o.t, o.on ? o.glow : 0.f); u4(r, p, "u_hue", o.hue[0], o.hue[1], o.hue[2], o.rim);
}
/* The same floor as every ray sees it: a disc of dull light, its cracks are too fine for them. */
void rite_floor(Renderer &r, Prog &p) {
    const RiteNow &o = r.rite; const float k = o.on ? o.heat * o.heat : 0.f;
    u4(r, p, "u_coal", o.at.x, o.at.z, std::max(.1f, o.reach), k * .42f);
}

/* What flies, crawls and rolls: every grain's place follows from the tick alone. */
void rite_cards(Renderer &r, bool calm) {
    const RiteNow &o = r.rite; if (!o.on) return;
    const V3 eye{r.eye[0], r.eye[1], r.eye[2]}, right = normalize(V3{r.cam[0], r.cam[3], r.cam[6]}), up_ = normalize(V3{r.cam[1], r.cam[4], r.cam[7]}), up{0, 1, 0}, look = normalize(V3{r.cam[2], r.cam[5], r.cam[8]});
    const auto card = [&](int c, const V3 &p, const V3 &x, float w, const V3 &y, float h, float a, float b, float g, float k, float age, float seed, float soft, float size) {
        if (r.fx_card.size() >= 1100 || k <= .004f) return;
        const V3 e = p - eye; const float far_ = std::sqrt(dot(e, e)); if (far_ < .35f || dot(e, look) < .12f) return;
        r.fx_card.push_back({{p.x, p.y, p.z, (float)c, x.x * w, x.y * w, x.z * w, w, y.x * h, y.y * h, y.z * h, h, a, b, g, k, age, seed, soft, size}, far_});
    };
    /* one glowing grain that went from q to p */
    const auto grain = [&](const V3 &p, const V3 &q, float R, float heat, float k) {
        const V3 d = p - q; float x = dot(d, right), y = dot(d, up_), l = std::sqrt(x * x + y * y); if (l < 1e-5f) { x = 1; y = 0; l = 1e-5f; }
        const V3 X = right * (x / l) + up_ * (y / l), Y = right * (-y / l) + up_ * (x / l); const float L = l * .5f + R * 7, W = R * 7;
        card(CARD_SPARK, (p + q) * .5f, X, L, Y, W, heat, l * .5f, 0, k, o.t, R, .02f, R);
    };
    const auto H = [](int i, int salt) { return fx_hash((uint32_t)i * 2654435761u + (uint32_t)salt * 40503u + 17u); };
    const float T = o.T, boom = o.boom * 30, stay = o.dread > 0 || o.column > 0 || o.armed > 0 ? 1.f : 0.f;
    if (stay <= 0) return;
    /* Embers and ash: they rise out of the cracks and go round him, faster as it gathers. What rises was born earlier: so many as then. */
    const auto born = [&](float at) { return at < kBurst ? .16f * ease(6, 30, at) + .70f * ease(30, 150, at) : at < 285 ? 1.f : at < kRiteEnd ? .60f - .25f * ease(285, 336, at) : .33f * std::exp(-(at - kRiteEnd) / 26) + .16f; };
    for (int i = 0; i < 260; ++i) {
        const float life = 34 + 56 * H(i, 1), c = T / life + H(i, 2); const int n = (int)std::floor(c); const float f = c - (float)n, at = T - f * life; const int s = i * 131 + n * 7;
        if (H(s, 3) > born(at) || at < 6) continue;
        const float a0 = 6.2832f * H(s, 4), r0 = (.18f + .85f * H(s, 5)) * std::min(1.5f, .55f + .28f * o.reach), spin = (1.1f + 2.2f * H(s, 6)) * (1 + 1.6f * std::min(1.f, o.column)), rise = .9f + 1.9f * H(s, 7) * H(s, 8) + .8f * std::min(1.f, o.column);
        const V3 mid = at > kRiteEnd ? o.him : o.at;
        const auto place = [&](float u) { const float sec = u * life / 30, a = a0 + spin * sec, d = r0 * (1 - .45f * std::sin(std::min(1.f, u) * 3.1416f)) + .06f * std::sin(sec * 7 + a0 * 3); return mid + V3{std::cos(a) * d, .01f + rise * sec * (.45f + .55f * u) + .05f * std::sin(sec * 5 + a0), std::sin(a) * d}; };
        const float R = .0016f + .0034f * std::pow(H(s, 9), 3.f), k = std::min(1.f, f * 9) * std::min(1.f, (1 - f) * 2.6f) * (.75f + .25f * std::sin(T * .9f + a0 * 5));
        grain(place(f), place(std::max(0.f, f - .7f / life)), R, (.24f + .46f * H(s, 10) * H(s, 11)) * (1 - .55f * f) + .10f * o.heat, k * (calm ? .7f : 1.f));
    }
    /* A red ground haze, thicker as it gathers. */
    const auto fume = [&](const V3 &p, float R, float k, float age, float seed, float dark) { card(CARD_FUME, p, right, R * 1.25f, up_, R * 1.25f, .20f * dark, .17f * dark, .16f * dark, k, age, seed, .35f, R); };
    for (int i = 0; i < 18; ++i) {
        const float life = 70 + 50 * H(i, 41), c = T / life + H(i, 42); const int n = (int)std::floor(c); const float f = c - (float)n, at = T - f * life; const int s = i * 53 + n * 11; if (at < 40) continue;
        const float a = 6.2832f * H(s, 43) + f * .5f, d = (.35f + 1.1f * H(s, 44)) * std::min(1.4f, .4f + .35f * o.reach), R = .22f + .30f * f + .16f * H(s, 45);
        fume(o.at + V3{std::cos(a) * d, .10f + .30f * f, std::sin(a) * d}, R, .34f * std::sin(3.1416f * f) * o.dread * (.4f + .6f * o.heat), .22f + .45f * f, (float)(s % 97) * .37f, 1.f);
    }
    if (boom >= 0) {
        /* It breaks loose: dust runs over the floor, sparks jump and bounce. */
        if (boom < 44) for (int i = 0; i < 30; ++i) {
            const float a = 6.2832f * ((float)i + .7f * H(i, 51)) / 30, f = boom / (26 + 18 * H(i, 52)); if (f >= 1) continue;
            const float d = o.wave * (.80f + .16f * H(i, 53)), R = .16f + .55f * std::sqrt(f) * (.7f + .6f * H(i, 54)); if (d > 4.6f) continue;
            fume(o.at + V3{std::cos(a) * d, R * .42f, std::sin(a) * d}, R, .62f * (1 - f) * (1 - f) * std::min(1.f, boom * .5f), .15f + .6f * f, (float)i * 1.37f, 1.3f);
        }
        for (int i = 0; i < 300; ++i) {
            /* most with the blow, the rest in spurts while the pillar stands */
            const bool first = i < 130; const float every = 15; const int wave = first ? 0 : 1 + (i - 130) % 7; const float from = first ? 0 : (float)wave * every + 5 * H(i, 60), sec = (boom - from) / 30, life = .45f + 1.05f * H(i, 61);
            if (sec <= 0 || sec > life) continue;
            const float a = 6.2832f * H(i, 62), v = (first ? 1.6f + 4.6f * H(i, 63) : 1.0f + 2.8f * H(i, 63)), vy = first ? 1.2f + 4.6f * H(i, 64) : 1.6f + 3.0f * H(i, 64), r0 = .15f + .35f * H(i, 65);
            const auto place = [&](float s) {
                s = std::max(0.f, s); const float d = r0 + v * (1 - std::exp(-s * 1.5f)) / 1.5f; float y = .03f, u = vy, left = s;
                for (int b = 0; b < 4; ++b) { const float air = 2 * u / 9.8f; if (left < air || b == 3) { y = .004f + (left < air ? u * left - 4.9f * left * left : 0); break; } left -= air; u *= .42f; }
                return o.him + V3{std::cos(a) * d, y, std::sin(a) * d};
            };
            const float g = 1 - sec / life; grain(place(sec), place(sec - (.018f + .022f * H(i, 67))), .0015f + .0030f * H(i, 66) * H(i, 68), std::min(.92f, .28f + g * .72f), std::min(1.f, g * 2.2f) * (.35f + .65f * H(i, 69)));
        }
    }
    if (o.column > .01f) {
        const V3 e = normalize(V3{eye.x - o.him.x, 0, eye.z - o.him.z}, V3{0, 0, 1}), side{e.z, 0, -e.x}; const float R = .82f, tall = 3.5f;
        const float rise = ease(0, 7, boom), fall_ = 1 - .75f * ease(240, 292, T);
        for (int i = 0; i < 11; ++i) {       /* fire round him: high behind his back, at his knees before him */
            const float a = 6.2832f * ((float)i + .5f * H(i, 111)) / 11 + o.t * .55f, back = -(std::cos(a) * e.x + std::sin(a) * e.z), high = (.34f + 1.05f * ease(-.35f, .55f, back)) * (.78f + .40f * H(i, 112)) * (.25f + .75f * rise) * fall_, d = .46f + .26f * H(i, 113);
            const V3 foot = o.him + V3{std::cos(a) * d, -.03f, std::sin(a) * d}; const float H_ = high * 1.95f;
            card(CARD_HELL, foot + up * H_, side, H_ * .66f, up, H_, o.hue[0], o.hue[1], o.hue[2], std::min(1.f, o.column) * (.55f + .45f * ease(-.35f, .4f, back)), o.t, 3.1f + (float)i * 5.7f, .14f, high);
        }
        card(CARD_PILLAR, o.him + e * (R * .98f) + up * (tall * .5f - .12f), side, R * 1.45f, up, tall * .5f + .16f, o.hue[0], o.hue[1], o.hue[2], o.column * (calm ? .75f : 1.f), o.t, 3.f, 9.f, R);
    }
    const float strike = calm ? 0.f : rite_strike(o);
    const float charge = o.brief && !calm ? o.charge * (.32f + .32f * o.beat) : 0.f;
    if (o.column > .03f || (o.boom < 0 && T > 118) || charge > .03f || strike > .03f) {
        /* Lightning: up the pillar behind him, from the floor to his body, and crawling over the stones. A new set every three ticks, each its own while. */
        const Body &b = r.body_[o.slot]; const uint32_t hidden = r.newer->actor[o.slot].hidden; const V3 away = normalize(V3{o.him.x - eye.x, 0, o.him.z - eye.z}, V3{0, 0, 1}), side{away.z, 0, -away.x};
        const float power = o.brief ? charge : o.boom < 0 ? .35f * ease(118, 150, T) * (T < 150 ? 1.f : 1 - ease(150, 156, T)) : std::min(1.f, o.column * (calm ? 1.f : 1.5f));
        const auto thread = [&](const V3 &p, const V3 &q, const float *c, float k, float seed, bool flat) {
            const V3 d = q - p; const float len = std::sqrt(dot(d, d)); if (len < .05f) return;
            const V3 m = (p + q) * .5f, x = d * (1 / len), e = normalize(eye - m); const float on = dot(x, e); k *= 1 - ease(.62f, .86f, std::abs(on)); if (k <= 0) return;      /* seen end on it would be a coil */
            const V3 y = flat ? normalize(cross(up, x), side) : normalize(cross(e, x), up);
            card(CARD_ARC, m, x, len * .55f, y, std::max(.02f, len * (flat ? .20f : .16f)), c[0], c[1], c[2], k * (calm ? .065f : 1.f), o.t, seed, .10f, len * .5f);
        };
        const float red[3] = {1.f, .13f, .055f};
        /* Fork behind both shoulders, split again where the bolt hits the
         * stones. The fighter's silhouette stays clear in the close shot. */
        if (strike > .03f) for (int sign : {-1, 1}) {
            const float cold[3] = {.45f, .57f, 1.f};
            const float seed = (sign < 0 ? 23.f : 56.f) + (T >= 288 ? 13.f : 0.f);
            const V3 out = side * (float)sign, foot = o.him + out * .68f + away * .28f + up * .03f;
            const V3 fork = foot + up * (o.brief ? 1.05f : 1.58f) + away * .24f;
            thread(foot, fork, cold, strike, seed, false);
            thread(fork, fork + up * (o.brief ? 1.25f : 2.2f) + out * .33f, cold, strike, seed + 1, false);
            thread(fork, foot + out * .87f + away * .44f, o.hue, strike * .72f, seed + 2, false);
            thread(foot, foot + out * 1.27f - away * .66f, cold, strike * .83f, seed + 3, true);
        }
        for (int i = 0; i < 15; ++i) {
            if (o.brief && ((i >= 2 && i < 5) || (i >= 7 && i < 11))) continue;
            const float c = T / (3.f + 2.5f * H(i, 71)) + H(i, 72); const int n = (int)std::floor(c); const float f = c - (float)n; const int s = i * 977 + n * 13; if (H(s, 73) > .30f + .55f * power) continue;
            const float k = power * (1 - f * f) * (.55f + .6f * H(s, 74)), *hue = H(s, 75) < .55f ? red : o.hue, a = 6.2832f * H(s, 76), seed = (float)(s % 4096) * .173f;
            const auto skin = [&](int salt) { for (int tries = 0; tries < 6; ++tries) if (!b.p.empty()) { const size_t at = std::min(b.p.size() - 1, (size_t)(H(s, salt + tries) * (float)b.p.size())); const unsigned part = b.mesh->tris[at / 3].part; if (part >= 32 || !(hidden >> part & 1u)) return b.p[at]; } return o.him + up; };
            if (i < 5) {                     /* behind him, from the floor to over his head */
                if (o.boom < 0) continue;
                const float w = .25f + .55f * H(s, 77), z = (H(s, 78) < .5f ? -1.f : 1.f) * w; const V3 p = o.him + away * (.25f + .35f * H(s, 79)) + side * z, q = p + side * (.5f * (H(s, 80) - .5f)) + up * (1.7f + 1.5f * H(s, 81)); thread(p + up * .02f, q, hue, k * 1.1f, seed, false);
            } else if (i < 9) {              /* out of the floor into him */
                const float d = .55f + 1.1f * H(s, 77); thread(o.him + V3{std::cos(a) * d, .02f, std::sin(a) * d}, skin(83), hue, k * .85f, seed, false);
            } else if (i < 11) { const V3 p = skin(83), q = skin(91); if (const V3 d = p - q; dot(d, d) < .5f) { const V3 e = normalize(eye - p) * .05f; thread(p + e, q + e, hue, k * .55f, seed, false); } }
            else { const float d0 = .2f + .5f * H(s, 77), d1 = d0 + .5f + 1.2f * H(s, 78), b1 = a + (H(s, 79) - .5f) * .9f; thread(o.at + V3{std::cos(a) * d0, .025f, std::sin(a) * d0}, o.at + V3{std::cos(b1) * d1, .025f, std::sin(b1) * d1}, hue, k * .9f, seed, true); }
        }
    }
    /* Afterwards he smokes, and so do the cracks. */
    if (T > 225 && T < kRiteEnd + 60) for (int i = 0; i < 14; ++i) {
        const float life = 46 + 40 * H(i, 101), c = T / life + H(i, 102); const int n = (int)std::floor(c); const float f = c - (float)n, at = T - f * life; const int s = i * 61 + n * 17; if (at < 215 || at > kRiteEnd + 20) continue;
        const bool his = i < 6; const float a = 6.2832f * H(s, 103), d = his ? .20f * H(s, 104) : .3f + 1.6f * H(s, 104), R = (his ? .18f : .14f) + .42f * f;
        const V3 foot = his ? o.him + up * (.5f + .9f * H(s, 105)) : o.at; fume(foot + V3{std::cos(a) * d + .10f * f, .06f + (his ? 1.0f : .9f) * f, std::sin(a) * d}, R, (his ? .30f : .36f) * std::sin(3.1416f * std::sqrt(f)) * ease(220, 262, T) * (1 - ease(kRiteEnd, kRiteEnd + 60, T)), .25f + .55f * f, (float)(s % 89) * .53f, 1.1f);
    }
}
