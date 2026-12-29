/* tk_menu_render.cpp. Lengths are rows of the game's screen (480 to the height). */
static const char k_menu_vs[] = R"(#version 330
void main() { vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2); gl_Position = vec4(p * 2. - 1., 0., 1.); }
)";
/* Alpha of the kept picture: 1 where the game drew something in front of its fire. */
static const char k_menu_front_fs[] = R"(#version 330
uniform sampler2D u_page, u_behind; uniform vec4 u_rect, u_puv, u_buv;
out vec4 frag;
void main() {
  vec2 q = (gl_FragCoord.xy - u_rect.xy) / u_rect.zw; float a = 0.;
  if (q.x >= 0. && q.x <= 1. && q.y >= 0. && q.y <= 1.) {
    q.y = 1. - q.y;
    vec3 d = abs(texture(u_page, mix(u_puv.xy, u_puv.zw, q)).rgb - texture(u_behind, mix(u_buv.xy, u_buv.zw, q)).rgb);
    a = smoothstep(.05, .30, max(d.r, max(d.g, d.b)));
  }
  frag = vec4(a);
}
)";
/* The pause: the standing picture sinks into the dark, an iron plate drops in on its
 * chains (tools/remaster/menu_plate.py), and the words, white on black in the game's
 * own page, are put on it. */
static const char k_menu_pause_fs[] = R"(#version 330
uniform sampler2D u_old, u_page, u_plate;
uniform vec4 u_pic, u_rect, u_puv;   /* the picture and in it the game's screen, pixels; its page */
uniform vec3 u_box;                  /* the text's rows from the middle, and how far the plate has come */
out vec4 frag;
const vec4 k_plate = vec4(220., 360., 30., 24.);                /* half its width, height, room left and above; rows */
vec3 lin(vec3 c) { return pow(c, vec3(2.2)); }
float lum(vec3 c) { return dot(c, vec3(.2126, .7152, .0722)); }
vec4 art(vec2 at, vec2 dx, vec2 dy) { vec2 n = vec2(526., 430.); vec4 c = textureGrad(u_plate, at / n, dx / n, dy / n); return vec4(lin(c.rgb), c.a); }
vec3 words(vec2 P, float k) { return textureLod(u_page, mix(u_puv.xy, u_puv.zw, clamp((P + vec2(.5 * u_rect.z / k, 240.)) * k / u_rect.zw, 0., 1.)), 0.).rgb; }
void main() {
  vec2 px = gl_FragCoord.xy - u_pic.xy, uv = px / u_pic.zw;
  float k = u_rect.w / 480.;                                    /* pixels to a row */
  vec2 P = vec2(px.x - u_rect.x - .5 * u_rect.z, u_rect.w * .5 - (px.y - u_rect.y)) / k;
  float in_ = u_box.z, drop = (1. - in_) * -56.;
  vec3 c = lin(texture(u_old, uv).rgb);
  c = mix(c, lum(c) * vec3(1.05, .96, .92), .45 * in_) * mix(1., .40 * mix(1., .45, smoothstep(.35, .95, length((uv - .5) * vec2(1.25, 1.05)))), in_);
  float top = u_box.x - 20. + drop, bottom = u_box.y + 20. + drop, half_h = .5 * k_plate.y;
  vec2 q = P - vec2(0., .5 * (top + bottom)), b = abs(q - vec2(7., 11.)) - vec2(k_plate.x - 14., .5 * (bottom - top) - 14.);
  c *= 1. - .72 * in_ * smoothstep(34., -10., length(max(b, 0.)) + min(max(b.x, b.y), 0.));
  vec2 dx = vec2(1. / k, 0.), dy = vec2(0., 1. / k);
  /* chains */
  float side = P.x < 0. ? -1. : 1., cx = P.x - side * 150.;
  if (abs(cx) < 12.5 && P.y < top + 2.) {
    vec4 s = art(vec2(513. + cx, .5 + 119. * fract((P.y - top + (side > 0. ? 37. : 0.)) / 120.)), dx, dy);
    c = mix(c, s.rgb * .80, s.a * in_);
  }
  /* the plate: its upper part hangs from the top, its lower part ends at the bottom, they meet in the middle */
  if (abs(P.x) < k_plate.x + k_plate.z - .5) {
    float u = P.x + k_plate.x + k_plate.z, a = P.y - top + k_plate.w, z = k_plate.w + k_plate.y - (bottom - P.y), meet = .5 * (bottom - top) + k_plate.w;
    vec4 up = art(vec2(u, clamp(a, .5, k_plate.w + half_h + 24.)), dx, dy), low = art(vec2(u, clamp(z, k_plate.w + half_h - 24., 429.5)), dx, dy);
    vec4 s = mix(up, low, smoothstep(-22., 22., a - meet + 7. * sin(P.x * .071) + 4. * sin(P.x * .19)));
    if (a < 0. || z > 430.) s.a = 0.;
    c = mix(c, s.rgb, s.a * smoothstep(0., .25, in_));
  }
  /* the words */
  float shown = smoothstep(.55, 1., in_);
  if (shown > 0. && abs(P.x) < 199. && P.y > u_box.x + 1. && P.y < u_box.y - 1.) {
    vec3 t = words(P, k), s = words(P - vec2(1.5, 2.1), k), halo = vec3(0);
    float ember = smoothstep(60., 70., P.y - u_box.x);          /* below the heading the bright line is the chosen one */
    if (ember > 0.) for (int i = 0; i < 24; ++i) { float w = (float(i) + fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.55)) * 2.399963, r = sqrt((float(i) + .5) / 24.) * 9.; halo += smoothstep(.62, .95, words(P + vec2(cos(w), sin(w)) * r, k)); }
    c *= 1. - .85 * shown * smoothstep(.04, .5, max(s.r, max(s.g, s.b)));
    c += halo / 24. * ember * shown * vec3(.62, .085, .012);
    float a = smoothstep(.03, .30, max(t.r, max(t.g, t.b))) * shown;
    c = mix(c, lin(t) * mix(1.7, 1., smoothstep(.1, .6, lum(t))), a);
  }
  frag = vec4(pow(clamp(c, 0., 1.), vec3(1. / 2.2)), 1.);
}
)";
static const char k_menu_fire_fs[] = R"(#version 330
uniform sampler2D u_old, u_new, u_old_wall, u_new_wall; uniform sampler2DArray u_fire, u_flow;
uniform vec4 u_walls;   /* clean old and new walls available, brightness, inverse gamma */
uniform vec4 u_pic;     /* picture in pixels: x, y, w, h */
uniform vec4 u_time;    /* clock, frames per second, frames, seed */
uniform vec4 u_burn;    /* the lower edge's fire, the wipe's, the row it has reached, embers left over */
uniform vec4 u_tile;    /* the loop: rows across, rows up, texels across, texels up */
uniform float u_home_scale;  /* wipe width / idle width when uncovering the main menu, zero otherwise */
uniform vec3 u_light;
uniform float u_lines, u_rise, u_calm, u_own;     /* u_own 1: the page is drawn by tk_front_render.cpp, its alpha says what stands in front */
out vec4 frag;

float hash(vec2 p) { vec3 q = fract(vec3(p.xyx) * .1031); q += dot(q, q.yzx + 33.33); return fract((q.x + q.y) * q.z); }
vec3 hash3(vec2 p) { vec3 q = fract(vec3(p.xyx) * vec3(.1031, .1030, .0973)); q += dot(q, q.yxz + 33.33); return fract((q.xxy + q.yzz) * q.zyx); }
float vn(vec2 p) { vec2 i = floor(p), f = fract(p); f = f * f * (3. - 2. * f);
  return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x), mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y); }
float fb(vec2 p) { float s = 0., a = .5; for (int i = 0; i < 5; ++i) { s += a * vn(p); p = mat2(.8, .6, -.6, .8) * p * 2.03 + 17.1; a *= .5; } return s / .96875; }
vec3 lin(vec3 c) { return pow(c, vec3(2.2)); }
float lum(vec3 c) { return dot(c, vec3(.2126, .7152, .0722)); }

/* One moment of the loop: the pictures before and after it, each moved along with the gas. */
float gas(vec2 q, float t) {
  if (q.y > 1. || q.y < 0.) return 0.;
  float f = t * u_time.y, i = floor(f), k = f - i, n = u_time.z; vec2 uv = vec2(q.x, 1. - q.y);
  float a = mod(i, n), b = mod(i + 1., n);
  vec2 m = (texture(u_flow, vec3(uv, a)).rg * 2. - 1. - 1. / 255.) * 64. / u_tile.zw;
  float x = texture(u_fire, vec3(uv - m * k, a)).r, y = texture(u_fire, vec3(uv + m * (1. - k), b)).r;
  x = mix(x, y, k); return x * x * sqrt(x);
}
/* The same without its detail: what lights things. */
float glow(vec2 q, float t, float lod) {
  float f = t * u_time.y, i = floor(f), n = u_time.z; vec2 uv = vec2(q.x, 1. - max(q.y, 0.));
  float x = mix(textureLod(u_fire, vec3(uv, mod(i, n)), lod).r, textureLod(u_fire, vec3(uv, mod(i + 1., n)), lod).r, f - i);
  return x * x * sqrt(x) * smoothstep(-.12, 0., q.y) * smoothstep(1.12, 1., q.y);
}
/* Glowing soot: deep orange where it is thin, nearly white where one looks through a lot of it. */
vec3 hot(float e) {
  return (1. - exp(-e * vec3(3.6, .95, .10))) * vec3(1., .62 + .38 * smoothstep(.2, 2.2, e), .30 + .55 * smoothstep(.7, 4., e));
}
float torn(float x) {                                          /* how far the page still hangs below the row reached */
  float r = u_burn.z * .004 + u_time.w;
  return 4. + 40. * smoothstep(.18, .85, fb(vec2(x * .011, r))) + 7. * vn(vec2(x * .12, r * 9.)) + 2.2 * vn(vec2(x * .5, r * 31.));
}
vec3 wall(sampler2D img, vec2 uv) {
  vec3 c = textureLod(img, vec2(uv.x, 1. - uv.y), 0.).rgb;
  return pow(max(c * u_walls.z, 0.), vec3(u_walls.w));
}
/* sparks and glowing ash on the rising air: four sheets of small sharp ones, drawn out by the
 * shutter, and one close to the lens and out of focus */
vec3 sparks(vec2 p, float foot, float t, float on) {
  vec3 s = vec3(0); float up = foot - p.y, from_bottom = u_lines + 5. - p.y;
  for (int l = 0; l < 5; ++l) {
    float k = float(l), size = l < 4 ? 38. + 17. * k : 150., v = 96. + 41. * k, a = p.y * .021 + t * .9 + k * 2.; vec2 q = p + vec2(k * 137. + 9. * sin(a), t * v), id = floor(q / size);
    vec3 h = hash3(id + k * 17.3); if (h.x < (l < 4 ? .60 : .72)) continue;
    vec2 d = (fract(q / size) - .15 - .7 * h.yz) * size; d.x += 3.5 * sin(t * 3.1 + h.y * 40.);
    /* The curtain and the newly exposed page share the same moving particles. Only their light changes. */
    float reach = 70. + 300. * h.z * h.z;
    float life = exp(-max(up, 0.) / reach) * smoothstep(-6., 30., up) * on;
    life = max(life, exp(-from_bottom / reach) * smoothstep(-6., 30., from_bottom) * u_burn.w);
    life *= .6 + .4 * sin(t * 23. + h.z * 70.);
    vec3 tint = mix(vec3(3.6, .80, .08), vec3(5.2, 2.3, .55), h.y);
    if (l < 4) { float r = mix(.30, .78, h.y * h.y); d.x += d.y * .189 * cos(a); d.y = sign(d.y) * max(abs(d.y) - v / 110., 0.); s += exp(-dot(d, d) / (r * r)) * life * tint * 1.5; }
    else s += smoothstep(1.06, .86, length(d) / (3.4 + 3. * h.y)) * life * tint * .028;
  }
  return s;
}

void main() {
  vec2 px = gl_FragCoord.xy - u_pic.xy, uv = px / u_pic.zw; float k = u_lines / u_pic.w, t = u_time.x;
  vec2 P = vec2((px.x - u_pic.z * .5) * k, (1. - uv.y) * u_lines);
  float wipe = u_burn.y, line = u_burn.z, bottom = u_lines + 5.;
  /* A fully lit idle flame already has full brightness on the first frame.
   * Let the line's travel take it in front of the lettering, independently of its light. */
  float lift = wipe > 0. ? smoothstep(0., .20 * u_lines, u_lines - line) : 0.;
  float offset = 90. * (1. - u_rise) * (1. - lift);
  float edge = wipe > 0. ? line + torn(P.x) + offset : 1e4, d = edge - P.y;
  bool old_page = d > 0.;
  /* The uncovered main menu runs the same idle animation it will keep after
   * the wipe. Only the departing page's fire travels with the torn edge. */
  bool home = !old_page && u_home_scale > 0., lit_page = old_page || home;
  float foot = home ? bottom : min(bottom + offset, edge + 5.);
  if (old_page && wipe > 0. && u_burn.x <= 0.) {
    /* An unlit page starts the wipe below the picture. Bring the tips in
     * first, easing into the edge's speed as it reaches the bottom. */
    float below = max(line - u_lines, 0.);
    foot = edge + 5. + below * below / u_tile.y;
  }
  float up = foot - P.y, level = home ? 1. : max(u_burn.x, wipe);
  if (home) lift = 0.;
  vec4 page = old_page ? texture(u_old, uv) : texture(u_new, uv);
  if (!old_page && -d < 44. && u_walls.y > 0.) {
    /* Reveal the wall first. A bright selection plate poking through the burn reads as a second edge. */
    float reveal = smoothstep(12., 44., -d);
    page.rgb = mix(wall(u_new_wall, uv), page.rgb, reveal);
    if (home) page.a *= reveal;
  }
  if ((old_page ? u_walls.x > 0. : home && u_walls.y > 0.) && level > 0. && page.a < 1.) {
    /* Page RGB already contains the wall under premultiplied UI. Replace only that contribution.
     * Neither end of a displaced sample can pick up letters, even at translucent edges. */
    vec2 shake = (vec2(vn(vec2(P.x * .075, P.y * .05 + t * 7.)), vn(vec2(P.x * .06 + 31., P.y * .06 + t * 6.))) - .5) * 3.4 * level * exp(-max(up, 0.) / 95.) * smoothstep(-2., 26., up);
    vec2 at = uv + shake / k / u_pic.zw;
    vec3 delta = home ? wall(u_new_wall, at) - wall(u_new_wall, uv) : wall(u_old_wall, at) - wall(u_old_wall, uv);
    page.rgb = clamp(page.rgb + delta * (1. - page.a), 0., 1.);
  }
  float front = page.a * (1. - lift); vec3 c = lin(page.rgb);
  /* The words at the foot of the title stand in a dark hollow of the wall: the fire rises on
   * both sides of it and only licks into it from below. */
  float hollow = 0.;
  if ((home || u_burn.x > 0.) && lift < 1. && u_own <= 0.) {
    float n = u_lines / 480.; vec2 h = vec2(P.x / (352. * n), (P.y / n - 405.) / 74.);
    h += (vec2(vn(vec2(P.x * .023, P.y * .017 - t * 1.1)), vn(vec2(P.x * .027 + 9., P.y * .021 + t * 1.7))) - .5) * vec2(.12, .34);
    hollow = (home ? 1. : u_burn.x) * (1. - lift) * smoothstep(1.06, .60, pow(pow(abs(h.x), 5.) + pow(abs(h.y), 2.6), .28));
  }

  /* flames: two sheets of the same gas at different moments */
  vec2 q = vec2(P.x / u_tile.x, up / u_tile.y);
  if (home) q *= u_home_scale;
  float e = (gas(q, t) + .75 * gas(vec2(.37 - q.x * 1.27, q.y * 1.18), t + .97)) * smoothstep(0., 7., up) * 1.25 * (1. - .93 * hollow);
  float soft = glow(q, t, 4.) + .75 * glow(vec2(.37 - q.x * 1.27, q.y * 1.18), t + .97, 4.);
  float near = glow(vec2(q.x, .10), t, 5.) + .5 * glow(vec2(q.x, .24), t, 5.);     /* what burns below this column */

  /* its light on the picture: the picture's own relief, seen from the fire's side */
  float r = 1.3 / u_lines;
#define L(v) (old_page ? lum(texture(u_old, uv + (v)).rgb) : lum(texture(u_new, uv + (v)).rgb))
  float slope = L(vec2(0, r)) - L(vec2(0, -r)), side = L(vec2(r * u_pic.w / u_pic.z, 0)) - L(vec2(-r * u_pic.w / u_pic.z, 0));
  float lean = sin(t * 2.3 + P.x * .013) * .5 + sin(t * 5.1 + P.x * .029) * .3;
  float shine = old_page ? up : home ? min(up, -d * 1.6) : -d * 1.6;
  float fall = exp(-max(shine, 0.) / 150.) * (.35 + .9 * near);
  float mine = u_own * page.a, relief = mix(clamp(1. + 5.5 * (lit_page ? slope : -slope) + 3. * side * lean, .12, 3.2), 1., mine);
  float gilt = smoothstep(.16, .36, lum(c)) * smoothstep(.42, .20, min(c.b, c.g) / max(c.r, 1e-4));    /* gold letters painted on it */
  gilt = max(gilt, smoothstep(.50, .78, c.r) * max(smoothstep(.02, .12, c.r - c.b), smoothstep(.90, .98, min(c.g, c.b))));    /* and the white-hot ones of the chosen mode */
  gilt *= 1. - u_own;
  c *= 1. - .80 * hollow * (1. - front) * (1. - gilt);
  c *= 1. - .80 * level * exp(-max(lit_page ? up : 1e3, 0.) / 120.) * smoothstep(-20., 5., up) * (1. - .85 * max(front, .5 * gilt));     /* the eye adapts to the fire */
  c += (c * 1.9 + .06 * lum(c)) * relief * fall * level * (1. - .62 * hollow) * (1. - .55 * mine) * vec3(2.9, .98, .20) * u_light;

  /* a screen without fire: a lamp swings over its metal, thin smoke and dust drift past */
  float calm = wipe > 0. && !old_page ? 0. : u_calm * (1. - .85 * mine);
  if (calm > 0.) {
    vec2 lamp = vec2((.62 * sin(t * .37) + .22 * sin(t * .83 + 1.7)) * u_lines, u_lines * (.16 + .07 * cos(t * .74))), to = lamp - P;
    float near2 = dot(to / vec2(330., 250.), to / vec2(330., 250.)), lit = exp(-near2);
    vec2 toward = to / (length(to) + 70.);
    float lip = max(max(L(vec2(0, 3. * r)), L(vec2(0, -3. * r))), max(L(vec2(3. * r * u_pic.w / u_pic.z, 0)), L(vec2(-3. * r * u_pic.w / u_pic.z, 0))));
    float bare = 1. - smoothstep(.40, .62, max(lip, lum(page.rgb)));                /* letters and faces keep their edges */
    float bend = clamp((slope * toward.y + side * toward.x) * -5., -.55, .9) * bare;
    c *= 1. + calm * (.34 * lit - .09 + bend * (.25 + .75 * lit));
    float smoke = fb(vec2(P.x * .0062 - t * .045, P.y * .0095 + t * .06) + 1.6 * vn(vec2(P.x * .004 + t * .02, P.y * .006)));
    c += calm * vec3(.0017, .0016, .0015) * smoothstep(.30, .95, smoke) * (.35 + 1.5 * lit);
    for (int i = 0; i < 3; ++i) {
      float k2 = float(i), size = 62. + 30. * k2; vec2 g = P + vec2(k2 * 91. - t * (5. + 3. * k2), k2 * 53. + 5. * sin(t * .4 + k2) - t * (3.5 + k2)), id = floor(g / size);
      vec3 h = hash3(id + 7.7 * k2); vec2 m = (fract(g / size) - .2 - .6 * h.xy) * size; float w = mix(.34, .85, h.z * h.z);
      c += calm * step(.45, h.y) * exp(-dot(m, m) / (w * w)) * (.10 + 1.3 * lit) * (.5 + .5 * sin(t * (1. + h.x) + h.z * 40.)) * vec3(.115, .100, .080);
    }
  }
  vec3 fire = vec3(0);
  if (wipe > 0.) {
    if (old_page) {
      /* scorched, then charred, with embers creeping through the black */
      float n1 = fb(P * .040 + 3.), n2 = fb(P * .115 + 17.), h = d + 60. * (n1 - .5) + 22. * (n2 - .5);
      c = mix(c, c * vec3(.60, .36, .20), (1. - smoothstep(30., 135., h)) * lift);
      float black = 1. - smoothstep(3., 42., h); c = mix(c, vec3(.0085, .0055, .0042) * (.3 + 1.4 * n2), black * .97 * lift);
      float vein = smoothstep(.075, 0., abs(fb(P * .075 + vec2(0., t * .10)) - .5));
      fire += lift * vein * exp(-max(h - 1., 0.) / 15.) * (.35 + .9 * vn(P * .06 + t * 1.4)) * vec3(2.3, .42, .035);
      float live = .22 + 1.15 * vn(vec2(P.x * .10, r * 40. + t * 1.3)) * vn(vec2(P.x * .031 + 7., t * 2.1)) * 1.6;
      fire += (exp(-d / 1.05) * vec3(5.2, 2.1, .42) + exp(-d / 5.) * vec3(1.6, .32, .028)) * live;
    } else {
      float b = -d; c *= mix(.16, 1., smoothstep(0., 30., b));                /* under the hanging sheet */
      fire += exp(-b / .6) * vec3(1.6, .45, .06) + exp(-b / 34.) * (.35 + .8 * near) * vec3(.055, .017, .003);
    }
  }
  /* smoke, lit from below */
  float sm = smoothstep(.42, .85, fb(vec2(P.x * .0105 + 2.1 * vn(vec2(P.x * .006, t * .2)), P.y * .0085 + t * .62))) * smoothstep(20., 150., up) * exp(-max(up - 150., 0.) / 140.) * level;
  c = mix(c, vec3(.018, .012, .010) + vec3(.16, .050, .012) * exp(-max(up, 0.) / 120.), sm * .42 * (1. - front));

  vec3 burn = hot(e * level) * u_light;
  vec3 halo = soft * level * vec3(.30, .078, .012) * u_light;
  if (home) { float shade = smoothstep(0., 14., -d); burn *= shade; halo *= shade; }
  float over = 1. - max(front, .8 * gilt * hollow);
  c = c * (1. - .82 * over * clamp(burn.r, 0., 1.)) + (burn * 1.02) * over;
  c += halo * (.25 + .75 * over) + fire + sparks(P, foot, t, level) * (1. - .7 * page.a);
  c = mix(c, 1. - exp(-c * 1.6) * 1., smoothstep(.55, 1.6, max(c.r, max(c.g, c.b))));   /* film: no hard white */
  c = pow(clamp(c, 0., 1.), vec3(1. / 2.2)) + (hash(gl_FragCoord.xy + fract(t) * 61.) - .5) / 255.;
  frag = vec4(c, 1.);
}
)";
