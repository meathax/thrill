/* tk_kit.cpp. Light is worked out in linear colour and put out as display colour, multiplied by
 * its alpha. Lengths: v_px pixels from the picture's upper left corner, P the same in units. */
static const char k_kit_vs[] = R"(#version 330
layout(location=0) in vec4 i_box; layout(location=1) in vec4 i_uv; layout(location=2) in vec4 i_c0; layout(location=3) in vec4 i_c1;
layout(location=4) in vec4 i_p; layout(location=5) in vec4 i_r; layout(location=6) in vec4 i_clip; layout(location=7) in vec4 i_e;
uniform vec2 u_pic, u_type_px;
out vec2 v_q, v_uv, v_px; flat out vec4 v_box, v_cell, v_c0, v_c1, v_p, v_r, v_clip, v_e; flat out float v_k;
void main() {
  vec2 c = vec2(gl_VertexID & 1, gl_VertexID >> 1), mid = (i_box.xy + i_box.zw) * .5, d = (c - .5) * (i_box.zw - i_box.xy);
  int k = int(i_p.x + .5); float a = k == 5 || k == 6 ? i_r.x : 0.;
  vec2 p = mid + vec2(d.x * cos(a) - d.y * sin(a), d.x * sin(a) + d.y * cos(a));
  v_q = c; v_uv = mix(i_uv.xy, i_uv.zw, c); v_px = p; v_box = i_box; v_cell = i_uv; v_c0 = i_c0; v_c1 = i_c1; v_p = i_p; v_r = i_r; v_clip = i_clip; v_e = i_e;
  v_k = (i_box.w - i_box.y) / max(abs(i_uv.w - i_uv.y) * u_type_px.y, 1e-4);
  gl_Position = vec4(p.x / u_pic.x * 2. - 1., 1. - p.y / u_pic.y * 2., 0., 1.);
}
)";
/* v_p.x: 0 fill, 1 letter, 2 a letter's shadow or halo, 3 steel letter, 4 white-hot letter, 5 forged piece,
 * 6 its shadow, 7 picture, 8 plate, 9 glass, 10 glow, 11 dark, 12 tube */
static const char k_kit_fs[] = R"(#version 330
in vec2 v_q, v_uv, v_px; flat in vec4 v_box, v_cell, v_c0, v_c1, v_p, v_r, v_clip, v_e;   /* v_e: soft ends of the clip, how much the quad is grown */
 flat in float v_k;
uniform sampler2D u_back, u_type, u_forge, u_relief, u_steel, u_steel_n, u_img;
uniform vec2 u_pic, u_back_px, u_tone; uniform float u_now, u_unit, u_fire;
out vec4 frag;
const float NEAR = 8.;
float hash(vec2 p) { vec3 q = fract(vec3(p.xyx) * .1031); q += dot(q, q.yzx + 33.33); return fract((q.x + q.y) * q.z); }
float vn(vec2 p) { vec2 i = floor(p), f = fract(p); f = f * f * (3. - 2. * f);
  return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x), mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y); }
float fb(vec2 p) { float s = 0., a = .5; for (int i = 0; i < 4; ++i) { s += a * vn(p); p = mat2(.8, .6, -.6, .8) * p * 2.03 + 17.1; a *= .5; } return s / .9375; }
vec3 lin(vec3 c) { return pow(max(c, 0.), vec3(2.2)); }
vec3 out_(vec3 c) { c = mix(c, 1. - exp(-c * 1.35), smoothstep(.45, 1.5, max(c.r, max(c.g, c.b)))); return pow(max(c, 0.), vec3(1. / 2.2)); }
float lum(vec3 c) { return dot(c, vec3(.2126, .7152, .0722)); }
/* The picture behind, blurred: a B-spline over the small copy of size `lod` (a whole number), of which no step is left to see. */
vec3 room(vec2 px, int lod) {
  int max_lod = max(int(floor(log2(max(max(u_back_px.x, u_back_px.y), 1.)))), 0);
  int clod = clamp(lod, 0, max_lod);
  vec2 n = max(vec2(textureSize(u_back, clod)), vec2(1.)), x = clamp(vec2(px.x / u_pic.x, 1. - px.y / u_pic.y), 0., 1.) * n - .5, i = floor(x), f = x - i;
  vec2 w0 = (1. - f) * (1. - f) * (1. - f) / 6., w1 = (4. - 6. * f * f + 3. * f * f * f) / 6., w3 = f * f * f / 6., w2 = 1. - w0 - w1 - w3;
  vec2 a = w0 + w1, b = w2 + w3, p = (i - .5 + w1 / a) / n, q = (i + 1.5 + w3 / b) / n; float l = float(clod);
  return (textureLod(u_back, p, l).rgb * a.x + textureLod(u_back, vec2(q.x, p.y), l).rgb * b.x) * a.y
       + (textureLod(u_back, vec2(p.x, q.y), l).rgb * a.x + textureLod(u_back, q, l).rgb * b.x) * b.y;
}
/* a box with its corners cut off: distance, and which way its outline lies (y up) */
float cutbox(vec2 p, vec2 b, float c, out vec2 g) {
  vec2 s = vec2(p.x < 0. ? -1. : 1., p.y < 0. ? 1. : -1.); p = abs(p) - b; float d = max(p.x, p.y), e = (p.x + p.y + c) * .70711;
  g = p.x > p.y ? vec2(s.x, 0.) : vec2(0., s.y); if (c > 0. && e > d) { d = e; g = s * .70711; }
  return p.x > 0. && p.y > 0. && c <= 0. ? length(p) : d;
}
/* Iron under a warm lamp at the upper left, a fire below and the room around it. n: y up. bare: 0 black, 1 rubbed. */
vec3 iron(vec2 P, vec3 n, float bare, float rusty) {
  vec4 m = texture(u_steel_n, P / 1024.); vec3 s = lin(texture(u_steel, P / 1024.).rgb); float g = lum(s);
  n = normalize(vec3(n.xy + (m.xy * 2. - 1.) * mix(.50, .34, bare), n.z));
  float ru = clamp(m.a * rusty * 1.5, 0., 1.) * (1. - .7 * bare), gl = mix(.10 + .32 * m.b, .50 + .45 * m.b, bare) * (1. - .85 * ru);
  vec3 a = mix(vec3(.030, .031, .034) * (.45 + 3.2 * g), vec3(.40, .41, .43) * (.62 + 2.2 * g + .3 * m.b), bare); a = mix(a, vec3(.105, .030, .009) * (.6 + 2.5 * g), ru * .75);
  const vec3 K = vec3(-.421, .661, .621), HK = vec3(-.234, .367, .900), F = vec3(.10, -.86, .50);
  float kd = max(dot(n, K), 0.), hs = max(dot(n, HK), 0.);
  vec3 c = a * (.16 + 1.45 * kd) * vec3(1., .965, .91) + pow(hs, mix(9., 90., gl)) * mix(.012, 1.15, gl) * mix(.34, 1., bare) * vec3(1., .95, .87);
  c += (a * 1.7 + .022 * gl) * max(dot(n, F), 0.) * vec3(1., .27, .035) * (.10 + 1.5 * u_fire);
  c += lin(room(v_px + vec2(n.x, -n.y) * vec2(420., 520.) * u_unit - vec2(0., 60. * u_unit), 3)) * mix(a, vec3(.55), gl) * (.18 + 1.0 * gl * (1.15 - n.z));
  return c;
}
vec3 ember(float h) { return vec3(1.9, .20, .010) * smoothstep(.10, .70, h) + vec3(1.5, .66, .09) * smoothstep(.55, 1.05, h) + vec3(.9, .85, .55) * smoothstep(.95, 1.5, h); }
vec3 heat_up(vec3 c, float h) { return c * (1. - .92 * smoothstep(.08, .55, h)) + ember(h); }     /* what glows shows its own light, not the lamp's */

vec4 fill() {
  vec2 g, b = (v_box.zw - v_box.xy) * .5 - v_e.y, m = v_px - (v_box.xy + v_box.zw) * .5; float d = v_p.y < 0. ? length(m) - b.x : cutbox(m, b, v_p.y, g);      /* a cut below 0: round */
  if (v_p.w > 0.) d = abs(d + v_p.w * .5) - v_p.w * .5;
  float a = v_p.z > 0. ? smoothstep(v_p.z, -v_p.z, d) : clamp(.5 - d, 0., 1.);
  vec2 q = clamp((v_px - v_box.xy - v_e.y) / max(b * 2., 1.), 0., 1.);
  vec4 c = mix(v_c0, v_c1, v_r.y > .5 ? q.x : q.y); a *= c.a; return vec4(c.rgb * a, a);
}

/* Lettering. The outline is looked up at four points of the pixel. */
float cover(float grow) {
  vec2 dx = dFdx(v_uv), dy = dFdy(v_uv); float s = 0., k = 2. * NEAR * v_k;
  for (int i = 0; i < 4; ++i) { vec2 o = i == 0 ? vec2(-.125, -.375) : i == 1 ? vec2(.375, -.125) : i == 2 ? vec2(-.375, .125) : vec2(.125, .375);
    s += clamp((texture(u_type, v_uv + dx * o.x + dy * o.y, -.5).r - .5) * k * 1.25 + .5 + grow, 0., 1.); }
  return s * .25;
}
float deep() { return (texture(u_type, v_uv).a - .5) * 2. * v_r.w * v_k; }      /* pixels inside the outline */
vec4 letter() { float a = cover(0.); vec4 c = mix(v_c0, v_c1, clamp((v_px.y - v_r.y) / max(v_r.z - v_r.y, 1.), 0., 1.)); a *= c.a; return vec4(c.rgb * a, a); }
vec4 cast_letter() {
  float D = deep();
  if (v_p.z > .5) { float e = exp(min(D, 0.) / v_p.y * 2.6) * smoothstep(-v_r.w * v_k, -v_r.w * v_k * .55, D); return vec4(v_c0.rgb * v_c0.a * e, 0.); }
  float a = smoothstep(-v_p.y, v_p.y * .35, D) * v_c0.a; return vec4(v_c0.rgb * a, a);
}
/* Hammered steel: a bright sky above, a dark horizon across the middle, the fire below; its bevel catches the lamp. */
vec4 steel_letter() {
  float a = cover(0.) * v_c0.a; if (a <= .002) discard;
  vec4 t = texture(u_type, v_uv); vec2 P = v_px / u_unit; float D = max((t.a - .5) * 2. * v_r.w, 0.) * v_k, s = clamp(D / v_p.y, 0., 1.);
  vec2 g = t.gb * 2. - 1.; float y = clamp((v_px.y - v_r.y) / max(v_r.z - v_r.y, 1.), 0., 1.), lit = dot(g / max(length(g), .2), vec2(-.447, .894));
  vec4 m = texture(u_steel_n, P / 700.); float grit = texture(u_steel, P / 700.).g, big = fb(P * .024 + 3.);
  float h = y + (big - .5) * .36 + (grit - .45) * .14, face = mix(mix(1.02, .52, smoothstep(-.05, .50, h)), mix(.13, .40, smoothstep(.50, 1.10, h)), smoothstep(.44, .57, h));
  face = mix(face, .13, .0) * (.74 + .55 * grit) * (1. + .5 * dot(m.xy * 2. - 1., vec2(-.4, .9)));
  float rim = lit > 0. ? mix(face * 1.05, 1.55 - .55 * y, lit) : mix(face * .85, .030, min(1., -lit * 1.1));
  vec3 c = vec3(1., .975, .94) * mix(rim, face, smoothstep(.30, 1., s));
  float ru = smoothstep(.56, .74, fb(P * .045 + 21.) + .16 * (y - .5)) * .75; c = mix(c, vec3(.20, .062, .020) * (.35 + 2.2 * lum(c)), ru);
  c += vec3(.85, .20, .025) * max(-lit, 0.) * (1. - s) * smoothstep(.45, 1., y) * (.05 + .55 * u_fire);
  c *= lin(v_c0.rgb);
  if (v_p.z > .002) c = heat_up(c, v_p.z * (.36 + .95 * (fb(P * .04 + vec2(0., u_now * .35)) - .15) + .65 * (y - .45) + .40 * (1. - s)));
  if (v_p.w > -.5) { float x = v_px.x + (v_px.y - v_r.y) * .6 - v_p.w, w = 46. * u_unit; c += exp(-x * x / (w * w)) * (.25 + .9 * (1. - s)) * vec3(1., .96, .9); }
  return vec4(out_(c) * a, a);
}
/* iron at white heat: the skin of it black here and there, light everywhere else */
vec4 hot_letter() {
  float a = cover(0.) * v_c0.a; if (a <= .002) discard;
  vec2 P = v_px / u_unit; float D = max(deep(), 0.) / u_unit, y = clamp((v_px.y - v_r.y) / max(v_r.z - v_r.y, 1.), 0., 1.);
  float n = fb(P * .050 + vec2(0., u_now * .22)), m = fb(P * .17 - vec2(u_now * .05, 0.)), core = 1. - exp(-D / 5.5);
  float h = v_p.z * (.62 + .75 * core + .75 * (n - .5) + .35 * (m - .5) + .20 * y), skin = smoothstep(.60, .74, n * .55 + m * .55 + .10 * core) * (1. - y * .6);
  vec3 c = ember(h) * vec3(.80, .92, 1.) + vec3(.25, .20, .12) * smoothstep(.9, 1.5, h); c = mix(c, vec3(.16, .018, .003) + ember(h * .42), skin * .80);
  return vec4(out_(c * lin(v_c0.rgb)) * a, a);
}

/* Forged pieces: colour from Blender, moved by the light here. */
vec4 piece() {
  vec4 c = texture(u_forge, v_uv, -.6); if (c.a < .003) discard;
  vec4 m = texture(u_relief, v_uv, -.6); vec3 n = vec3((m.xy * 2. - 1.) * v_r.yz, 0.); float an = v_r.x; n.xy = vec2(n.x * cos(an) + n.y * sin(an), n.y * cos(an) - n.x * sin(an));
  n.z = sqrt(max(0., 1. - dot(n.xy, n.xy))); vec2 up = vec2(n.x, -n.y);
  vec3 k = lin(c.rgb / max(c.a, .003)); float peak = max(k.r, max(k.g, k.b));
  k *= mix(.75, 1.10, smoothstep(.01, .10, peak));
  k += m.b * lin(room(v_px + up * vec2(260., 330.) * u_unit + vec2(0., 90. * u_unit), 3)) * (.10 + .55 * (1. - n.z));
  k += (k * .9 + .02 * m.b) * max(dot(n, vec3(.10, -.86, .50)), 0.) * vec3(1., .26, .03) * 1.2 * u_fire;
  if (v_p.w > .5) k += smoothstep(.10, .42, 1. - n.z) * lin(room(v_px + up * 420. * u_unit, 2)) * .35 * vec3(.9, .7, .65);
  if (v_p.y > .002) { vec2 P = v_px / u_unit; float l = lum(k), h = v_p.y * (.42 + .95 * fb(P * .035 + vec2(0., u_now * .24))) * (.62 + .9 * min(l, .5)); k = heat_up(k, h) * mix(1., .22 + 1.15 * smoothstep(.004, .20, l), smoothstep(.08, .45, h)); }
  if (v_p.z > -.5) { float x = v_px.x + v_px.y * .55 - v_p.z, w = 46. * u_unit; k += exp(-x * x / (w * w)) * m.b * (.10 + .9 * pow(max(dot(n, vec3(-.35, .62, .70)), 0.), 6.)) * vec3(1., .97, .92); }
  float a = c.a * v_c0.a; return vec4(out_(k * lin(v_c0.rgb)) * a, a);
}
vec4 cast_piece() {
  vec2 g = v_c1.xy, lo = min(v_cell.xy, v_cell.zw) + g, hi = max(v_cell.xy, v_cell.zw) - g; float s = 0.;
  for (int i = 0; i < 12; ++i) {
    float r = sqrt((float(i) + .5) / 12.), a = float(i) * 2.39996; vec2 p = v_uv + g * r * .95 * vec2(cos(a), sin(a)), in_ = step(lo, p) * step(p, hi);
    s += in_.x * in_.y * textureLod(u_forge, p, 2.5).a;
  }
  s /= 12.; return vec4(0, 0, 0, v_c0.a * s * (1.6 - .6 * s));
}

vec4 picture() {
  vec2 dx = dFdx(v_uv), dy = dFdy(v_uv); vec4 t = vec4(0);
  for (int i = 0; i < 4; ++i) { vec2 o = i == 0 ? vec2(-.125, -.375) : i == 1 ? vec2(.375, -.125) : i == 2 ? vec2(-.375, .125) : vec2(.125, .375); t += texture(u_img, v_uv + dx * o.x + dy * o.y, -.75); }
  t *= .25; if (v_r.z < .5) t.rgb *= t.a;
  vec2 g; float d = cutbox(v_px - (v_box.xy + v_box.zw) * .5, (v_box.zw - v_box.xy) * .5, v_p.y, g);
  vec3 c = mix(t.rgb, vec3(lum(t.rgb)) * vec3(1.02, .99, .95), v_p.w); c = c * v_p.z / (1. + max(v_p.z - 1., 0.) * c) * v_c0.rgb;
  if (v_r.y > 0.) { float e = clamp(-d / v_r.y, 0., 1.); c *= .10 + .90 * e * e * (3. - 2. * e); }
  float a = clamp(.5 - d, 0., 1.) * v_c0.a; return vec4(c * a, t.a * a);
}

vec4 plate() {
  vec2 b = (v_box.zw - v_box.xy) * .5 - v_e.y, q = v_px - (v_box.xy + v_box.zw) * .5, P = v_px / u_unit, g; float u = u_unit;
  float d = cutbox(q, b, v_p.y, g) + ((vn(P * .021) - .5) * 3.0 + (vn(P * .13) - .5) * 1.3) * u * (v_r.w > 0. ? 1. : .4);
  float a = clamp(.5 - d, 0., 1.) * v_c0.a; if (a <= .002) discard;
  float s = clamp(-d / v_p.z, 0., 1.), steep = (1. - s) * 1.35 * v_r.w, worn = fb(P * .030 + 1.7), nick = fb(P * .15 + 8.), bare = 0.;
  float rub = clamp((1. - s) * 1.5 - .35 + 1.1 * (nick - .5), 0., 1.) * step(0., v_r.w); bare = clamp(v_p.w * (.45 + .30 * worn + 1.3 * texture(u_steel_n, (P + v_c1.x) / 1024.).b) + rub * .80, 0., 1.);
  vec3 c = iron(P + v_c1.x, normalize(vec3(g * steep + .10 * (vec2(vn(P * .012), vn(P * .012 + 40.)) - .5), 1.)), bare, v_r.z * (.35 + 1.4 * smoothstep(.45, .75, worn)));
  float inner = clamp(-d / (46. * u), 0., 1.); c *= v_r.w > 0. ? mix(.78, 1., inner) * mix(1.25, .80, clamp(v_q.y, 0., 1.)) : mix(.10, .62, smoothstep(0., 1., inner)) * mix(.55, 1., clamp((q.y + b.y) / (60. * u), 0., 1.));
  if (v_r.y > .002) {                                             /* it lay in the fire: the edges still glow, most of all below */
    float low = clamp((q.y / b.y) * .5 + .5, 0., 1.), e = exp(d / (11. * u)) * (.42 + .95 * low) + .36 * exp(-(b.y - q.y) / (30. * u)) * low;
    c = heat_up(c, v_r.y * e * (.62 + 1.1 * fb(P * vec2(.028, .05) + vec2(u_now * .12, u_now * .42))) * (.85 + .5 * nick));
  }
  return vec4(out_(c * lin(v_c0.rgb)) * a, a);
}
vec4 glass() {
  vec2 b = (v_box.zw - v_box.xy) * .5 - v_e.y, q = v_px - (v_box.xy + v_box.zw) * .5, P = v_px / u_unit, g; float d = cutbox(q, b, v_p.y, g);
  float a = clamp(.5 - d, 0., 1.) * v_c0.a; if (v_r.z > 0.) a *= 1. - smoothstep(v_box.z - v_r.z, v_box.z, v_px.x); if (a <= .002) discard;
  vec3 c = room(v_px, int(v_p.z + .5)) * v_p.w + v_c0.rgb * (.55 + .45 * fb(P * .006 + 5.)) * .5;
  c *= mix(.72, 1., smoothstep(0., 90., -d / u_unit));
  float e = exp(d / (1.6 * u_unit)); c += v_r.y * e * (.10 + .30 * max(g.y * .8 - g.x * .3, 0.)) * vec3(1., .93, .85) * (.6 + .8 * vn(P * .02));
  return vec4(max(c, 0.) * a, a);
}
vec4 glow() { vec2 q = v_q * 2. - 1.; float r = dot(q, q); return vec4(v_c0.rgb * v_c0.a * exp(-r * 3.6) * smoothstep(1., .55, r), 0); }
vec4 dark() { vec2 d = max(abs(v_q * 2. - 1.) - .35, 0.) / .65; float k = 1. - smoothstep(0., 1., length(d)); return vec4(0, 0, 0, v_c0.a * k * k); }

vec4 tube() {
  float tall = (v_box.w - v_box.y) / u_unit, len = (v_box.z - v_box.x) / u_unit, t = u_now, y = v_q.y * 2. - 1., seed = v_p.w; vec2 p = v_q * vec2(len, tall);
  float r = tall * .5, ends = max(r - p.x, p.x - (len - r)), d = ends > 0. ? length(vec2(ends, p.y - r)) - r : abs(p.y - r) - r;
  float a = clamp(.5 - d * u_unit, 0., 1.) * v_c0.a; if (a <= .002) discard;
  float bulge = sqrt(max(0., 1. - y * y)), edge = v_p.y <= .5 ? -30. : v_p.y + 4. * bulge - 3. + .8 * sin(y * 3.4 + t * 3.1) + .5 * sin(y * 6.1 - t * 4.7);
  vec3 c = lin(room(v_px + vec2(0, -y * 34.) * u_unit, 3)) * .10 + vec3(.0009, .0007, .0007);
  c = mix(c, vec3(.0042, .0001, .0001), smoothstep(.50, .78, fb(p * vec2(.035, .06) + seed * 3.1)) * .75) * mix(.35, 1., bulge);
  float in_ = smoothstep(.7, -.7, p.x - edge);
  if (in_ > 0.) {
    vec2 q = p * vec2(.022, .046) + vec2(-t * .05, seed); q += .75 * vec2(fb(q * 1.6 + t * .06), fb(q * 1.6 + 7.3 - t * .05));
    float n = fb(q * 2.1), clot = smoothstep(.56, .74, fb(q * 3.3 + 3.));
    vec3 b = mix(vec3(.0085, .00005, .00006), vec3(.190, .0012, .0010), smoothstep(.22, .74, n)); b = mix(b, vec3(.52, .012, .006), smoothstep(.62, .92, n) * .55); b = mix(b, vec3(.002, 0., 0.), clot * .6);
    b *= mix(.22, 1.18, bulge); b += v_p.z * vec3(.80, .10, .008) * (.20 + .55 * n * bulge) + vec3(.55, .040, .012) * exp(-abs(p.x - edge + 2.4) / 2.2) * .5 * bulge;
    c = mix(c, b, in_);
  }
  c += exp(-(y + .58) * (y + .58) / .0144) * (.35 + .65 * vn(vec2(p.x * .022, 3. + seed))) * (vec3(.040) + lin(room(v_px + vec2(60., -150.) * u_unit, 3)) * .6);
  c += exp(-(y - .76) * (y - .76) / .0081) * (.004 + lin(room(v_px + vec2(0, 200.) * u_unit, 4)) * .16);
  return vec4(out_(c) * a, a);
}

void main() {
  float in_ = min(min(v_px.x - v_clip.x, v_clip.z - v_px.x), min(v_px.y - v_clip.y, v_clip.w - v_px.y)) + .5; if (in_ <= 0.) discard;
  int k = int(v_p.x + .5);
  vec4 c = k == 0 ? fill() : k == 1 ? letter() : k == 2 ? cast_letter() : k == 3 ? steel_letter() : k == 4 ? hot_letter() : k == 5 ? piece() : k == 6 ? cast_piece()
         : k == 7 ? picture() : k == 8 ? plate() : k == 9 ? glass() : k == 10 ? glow() : k == 11 ? dark() : tube();
  float soft_ = v_e.x; if (soft_ > 1.) { float e = clamp(min(v_px.y - v_clip.y, v_clip.w - v_px.y) / soft_, 0., 1.); in_ = min(in_, e * e * (3. - 2. * e)); }
  c *= clamp(in_, 0., 1.);
  if (u_tone.x != 1. || u_tone.y != 1.) {
    if (c.a > 1e-4) c.rgb = pow(max((c.rgb / c.a) * u_tone.x, 0.), vec3(u_tone.y)) * c.a;
    else c.rgb = pow(max(c.rgb * u_tone.x, 0.), vec3(u_tone.y));
  }
  if (c.a > .02) c.rgb += (hash(v_px + fract(u_now) * 61.) - .5) / 255. * c.a;                /* dark plates must not show steps */
  frag = c;
}
)";
/* A backdrop at the window's own size: Catmull-Rom, as wide as the picture shrinks. */
static const char k_kit_scale_vs[] = R"(#version 330
out vec2 v_q; void main() { v_q = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2); gl_Position = vec4(v_q * 2. - 1., 0., 1.); }
)";
static const char k_kit_scale_fs[] = R"(#version 330
uniform sampler2D u_img; uniform vec4 u_from; uniform vec2 u_to, u_tone;   /* texels: x0 y0 x1 y1, upper edge first; pixels */
in vec2 v_q; out vec4 frag;
float cr(float x) { x = abs(x); return x < 1. ? 1. + x * x * (1.5 * x - 2.5) : x < 2. ? 2. + x * (-4. + x * (2.5 - .5 * x)) : 0.; }
void give(vec3 c) { if (u_tone.x != 1. || u_tone.y != 1.) c = pow(max(c * u_tone.x, 0.), vec3(u_tone.y)); frag = vec4(c, 0.); }
void main() {
  vec2 p = mix(u_from.xy, u_from.zw, vec2(v_q.x, 1. - v_q.y)), k = max(abs(u_from.zw - u_from.xy) / u_to, vec2(1.));
  if (all(lessThan(abs(u_from.zw - u_from.xy - u_to), vec2(.01)))) { give(texelFetch(u_img, ivec2(p), 0).rgb); return; }
  ivec2 a = ivec2(ceil(p - .5 - 2. * k)), b = ivec2(floor(p - .5 + 2. * k)), top = textureSize(u_img, 0) - 1;
  ivec2 lo_b = clamp(ivec2(floor(min(u_from.xy, u_from.zw))), ivec2(0), top);
  ivec2 hi_b = clamp(ivec2(ceil(max(u_from.xy, u_from.zw))) - 1, lo_b, top);
  vec3 s = vec3(0), lo = vec3(9), hi = vec3(-9); float w = 0.;
  for (int j = a.y; j <= b.y; ++j) { float wy = cr((float(j) + .5 - p.y) / k.y);
    for (int i = a.x; i <= b.x; ++i) { float wx = cr((float(i) + .5 - p.x) / k.x); vec3 c = texelFetch(u_img, clamp(ivec2(i, j), lo_b, hi_b), 0).rgb;
      s += c * wx * wy; w += wx * wy; if (wx > .2 && wy > .2) { lo = min(lo, c); hi = max(hi, c); } } }
  give(clamp(s / max(w, 1e-6), lo, hi));
}
)";
