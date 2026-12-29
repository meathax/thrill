/* What the screens drawn at window resolution are made of: iron, glass, blood and lettering.
 * The front end (tk_front_render.cpp), pause, practice and the big words of a fight
 * (tk_words_render.cpp) and PC SETTINGS (tk_menu_view.cpp) all draw with this one pen.
 *
 * One unit is 1/2160 of the picture's height, (0, 0) its upper left corner; W() is 3840 at
 * 16:9 and 2880 at 4:3. Everything is drawn in the order it is asked for. Colours are display
 * colours, 0..1, not multiplied by their alpha. Render thread only; measuring works anywhere.
 */
#ifndef TK_KIT_H
#define TK_KIT_H
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "../title/psx_title_gore.h"

namespace tkkit {
#include "tk_ui_atlas.inc"
#define X(n, x, y, w, h) P_##n,
enum Part { TK_UI_PIECES(X) kParts };
#undef X

struct Col { float r = 1, g = 1, b = 1, a = 1; };
constexpr Col hex(unsigned v, float a = 1) { return {(float)(v >> 16 & 255) / 255, (float)(v >> 8 & 255) / 255, (float)(v & 255) / 255, a}; }
constexpr Col fade(Col c, float a) { return {c.r, c.g, c.b, c.a * a}; }
constexpr Col mix(Col a, Col b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t}; }
constexpr Col kIvory = hex(0xE9E0D0), kBone = hex(0xB6AB9A), kDim = hex(0x7F766A), kSteel = hex(0xC9CCD2), kEmber = hex(0xFF7A1E),
              kDeepEmber = hex(0xC23A0A), kBlood = hex(0x7A0A0C), kFresh = hex(0xB3151A), kGold = hex(0xF2B64E), kBlack = hex(0x000000);

struct Box { float x = 0, y = 0, w = 0, h = 0; float cx() const { return x + w / 2; } float cy() const { return y + h / 2; } };

enum Face { kDisplay, kStrong, kBody };          /* Metal Mania; Saira semi-condensed, bold and regular */
enum Ink { kPlain, kIron, kHot };                /* flat colour; bevelled steel; white-hot out of the fire */
enum Side { kLeft, kMiddle, kRight };
struct Type {
    Face face = kStrong;
    float cap = 40;                              /* height of a capital */
    Col col = kIvory;                            /* kIron: tints the steel (white = as it is) */
    Ink ink = kPlain;
    float track = 0;                             /* more room between letters, in capitals' heights */
    float shadow = .75f;                         /* the dark it stands in */
    float heat = 0;                              /* kIron: its lower edges take fire, 0..1 */
    Col halo = {0, 0, 0, 0};                     /* light around it */
    bool caps = false;                           /* write capitals */
    bool figures = false;                        /* figures all equally wide */
    float sweep = -1;                            /* kIron: a gleam runs across, 0..1 of the way; < 0 none */
};
struct Plate {
    float cut = 16, bevel = 8;                   /* corners cut off; width of the worked edge */
    float bare = .25f;                           /* 0 black iron .. 1 rubbed steel */
    float rust = .5f, heat = 0;                  /* ember in its edges */
    float alpha = 1, shadow = 1;
    bool sunk = false;                           /* a recess instead of a plate */
    Col tint = {1, 1, 1, 1};
};
struct Glass { float cut = 0, blur = 3 /* 0 .. 6, whole numbers: each doubles the width */; Col tint = {.10f, .095f, .10f, 1}; float keep = .20f /* of what is behind */, alpha = 1, rim = .5f, shadow = 0, melt = 0 /* its right edge thins out over so many units */; };
struct Art {                                     /* a forged piece */
    float heat = 0, alpha = 1, angle = 0, shadow = .7f, sweep = -1; bool mirror = false, flip = false, wet = false; Col tint = {1, 1, 1, 1};
};
struct Photo { float cut = 0, light = 1, grey = 0, alpha = 1, edge = 0 /* its rim sinks into the dark, units */; Col tint = {1, 1, 1, 1}; bool premultiplied = false; };

struct Target {
    int x = 0, y = 0, w = 0, h = 0;              /* the picture in the frame buffer, GL origin */
    unsigned fbo = 0; void (*bind)(void) = nullptr;   /* bind() wins over fbo */
    PsxTitleGoreProc proc = nullptr;
    double now = 0;
    float fire = 0;                              /* how much flames below the picture light the metal */
    float bright = 1, gamma = 1;                 /* as the player set them for the picture */
    bool same_back = false;                      /* what glass and metal mirror is still the last picture's */
    unsigned back_fbo = 0; int back_box[4] = {0, 0, 0, 0};   /* or taken from here (x, y, w, h) */
    bool guard = false;                          /* give every GL state back as it was */
};

class Kit {
public:
    /* False until the art has arrived; asks for it on the first call. */
    bool open(PsxTitleGoreProc proc);
    bool failed() const;
    struct Stand { int phase, waiting; unsigned opened, begun, ended, quads; int fbo, w, h; };
    Stand stand() const;                         /* for the debug commands */
    bool begin(const Target &t);
    void end();
    /* Everything but the pixels, without a window: for tests of the layouts. What was written, and where. */
    struct Line { std::string words; Box at; float alpha; };
    void rehearse(int w, int h) { t_ = {}; t_.w = w; t_.h = h; u_ = (float)h / 2160.f; w_ = (float)w / u_; q_.clear(); b_.clear(); f_.assign(1, {0, 0, 1, 1}); c_.assign(1, {-1e6f, -1e6f, 1e6f, 1e6f, 0}); lines_.clear(); noted_ = true; }
    const std::vector<Line> &lines() const { return lines_; }
    void at(double now) { now_ = now; }

    float W() const { return w_; }
    static constexpr float H() { return 2160; }
    float unit() const { return u_; }            /* pixels */
    double now() const { return now_; }

    /* What follows is shifted, scaled about (cx, cy) and faded; nested. */
    void push(float dx, float dy, float scale = 1, float cx = 0, float cy = 0, float alpha = 1);
    void pop();
    /* What follows is seen only inside; `soft` units fade above and below. Nested ones intersect. */
    void clip(const Box &b, float soft = 0);
    void unclip();
    // Hit testing uses canvas units, including every active transition and clip.
    Box hit_box(const Box &b) const {
        const Frame &f = f_.back();
        const Clip &c = c_.back();
        const float x = std::max(c.x0 / u_, f.dx + b.x * f.k);
        const float y = std::max(c.y0 / u_, f.dy + b.y * f.k);
        const float right = std::min(c.x1 / u_, f.dx + (b.x + b.w) * f.k);
        const float bottom = std::min(c.y1 / u_, f.dy + (b.y + b.h) * f.k);
        return {x, y, std::max(0.f, right - x), std::max(0.f, bottom - y)};
    }

    static float width(std::string_view s, const Type &t);
    /* y is the baseline. `room` > 0: longer text is set up to 14 % smaller, then cut with an ellipsis. Returns its width. */
    float text(float x, float y, std::string_view s, const Type &t, Side side = kLeft, float room = 0);
    static std::vector<std::string> wrap(std::string_view s, const Type &t, float room);
    /* From the first capital's top edge; returns the height used. */
    float paragraph(const Box &b, std::string_view s, const Type &t, float lead, Side side = kLeft, int most = 99);

    void fill(const Box &b, Col top, Col bottom, float cut = 0, float soft = 0);
    void fill(const Box &b, Col c, float cut = 0, float soft = 0) { fill(b, c, c, cut, soft); }
    void frame(const Box &b, float thick, Col c, float cut = 0);
    void fade_x(const Box &b, Col left, Col right);
    void glow(float cx, float cy, float w, float h, Col c);
    void dark(float cx, float cy, float w, float h, float power);
    void plate(const Box &b, const Plate &p = {});
    void glass(const Box &b, const Glass &g = {});
    /* a glass tube, `level` of it full of blood */
    void tube(const Box &b, float level, float seed = 0, float heat = 0, float alpha = 1);
    /* `high`: its height on the screen */
    void piece(Part p, float cx, float cy, float high, const Art &a = {});
    static float wide(Part p, float high);
    /* uv: u0 v0 u1 v1 of `tex`, its upper edge first */
    void picture(unsigned tex, const Box &b, const float uv[4], const Photo &p = {});
    /* a cell of assets/prompts/tk_prompts_4x.png; cell < 0: a key cap with that label */
    float prompt(int cell, std::string_view label, float x, float cy, float size, float alpha = 1);
    static float prompt_width(int cell, std::string_view label, float size);

    /* A picture put into a texture of the kit's own size and kept: see Shelf. */
    unsigned texture(int w, int h, int channels, const void *px, bool mips, bool repeat = false);
    void drop(unsigned &tex);
    /* Rows y .. y + n of a texture; px: its first one, `stride` pixels a row. */
    void rows(unsigned tex, int y, int w, int n, int channels, const unsigned char *px, int stride);
    /* `tex` (its rectangle uv, tw x th texels) sharply resampled over the whole target, no blending; for backdrops.
     * Texel for pixel it is a plain copy. The target's bright and gamma apply; alpha becomes 0. */
    void resample(unsigned tex, int tw, int th, const float uv[4], const Target &to);
    void resample_into(unsigned dst, int w, int h, unsigned tex, int tw, int th, const float uv[4]);

    void release(bool lost);

private:
    struct Quad { float box[4], uv[4], c0[4], c1[4], p[4], r[4], clip[4], e[4]; };
    struct Batch { size_t first; unsigned tex; };
    struct Frame { float dx, dy, k, alpha; };
    struct Clip { float x0, y0, x1, y1, soft; };
    Quad &put(int kind, const Box &b, unsigned tex = 0);
    void letters(float x, float y, std::string_view s, const Type &t, int pass);
    float w_ = 3840, u_ = 1; double now_ = 0;
    std::vector<Quad> q_; std::vector<Batch> b_; std::vector<Frame> f_; std::vector<Clip> c_;
    Target t_;
    std::vector<Line> lines_; bool noted_ = false;
    struct State; State *s_ = nullptr;
};
Kit &kit();                                      /* the one of this GL context */

/* 0..1 with a soft end, and springs' poor cousin: x follows `to` with the time constant `tau` seconds. */
inline float ease(float t) { t = t < 0 ? 0 : t > 1 ? 1 : t; const float k = 1 - t; return 1 - k * k * k; }
float follow(float x, float to, float dt, float tau);
} // namespace tkkit
#endif
