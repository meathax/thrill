#include "tk_launcher_art.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "../psxrecomp/runtime/third_party/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include "../src/remaster/tk_picture.h"
#include "../src/remaster/tk_type_atlas.inc"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

namespace tk::host {

namespace {

constexpr int kWallW = 1920, kWallH = 1080;

struct Decoded {
    tkpic::Data data;
    int w = 0, h = 0;
};

Decoded decode(const fs::path& file, int channels) {
    Decoded d;
    std::ifstream in(file, std::ios::binary);
    if (!in) return d;
    const std::vector<char> raw{ std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
    d.data = tkpic::load(raw.data(), raw.size(), channels, d.w, d.h);
    return d;
}

// The middle 16:9 of an RGB picture at the size of the wall, every pixel the mean of what it covers.
LauncherPicture middle_16_9(const Decoded& d) {
    LauncherPicture out;
    if (!d.data || d.w < 64 || d.h < 64) return out;
    const int cw = std::min(d.w, d.h * 16 / 9), ch = std::min(d.h, d.w * 9 / 16);
    const int left = (d.w - cw) / 2, top = (d.h - ch) / 2;
    out.w = std::min(kWallW, cw);
    out.h = std::min(kWallH, ch);
    out.rgba.resize((size_t)out.w * out.h * 4);
    uint8_t* to = out.rgba.data();
    for (int y = 0; y < out.h; ++y) {
        const int y0 = top + (int)((int64_t)y * ch / out.h), y1 = std::max(y0 + 1, top + (int)((int64_t)(y + 1) * ch / out.h));
        for (int x = 0; x < out.w; ++x, to += 4) {
            const int x0 = left + (int)((int64_t)x * cw / out.w), x1 = std::max(x0 + 1, left + (int)((int64_t)(x + 1) * cw / out.w));
            unsigned sum[3] = {}, n = (unsigned)((x1 - x0) * (y1 - y0));
            for (int sy = y0; sy < y1; ++sy) {
                const uint8_t* p = d.data.get() + ((size_t)sy * d.w + x0) * 3;
                for (int sx = x0; sx < x1; ++sx, p += 3) for (int c = 0; c < 3; ++c) sum[c] += p[c];
            }
            for (int c = 0; c < 3; ++c) to[c] = (uint8_t)((sum[c] + n / 2) / n);
            to[3] = 255;
        }
    }
    return out;
}

std::vector<unsigned> code_points(const std::string& s) {
    std::vector<unsigned> out;
    const char* p = s.c_str();
    while (const Uint32 c = SDL_StepUTF8(&p, nullptr)) out.push_back(c);
    return out;
}

const TypeGlyph* find_glyph(const TypeFace& f, unsigned code) {
    const TypeGlyph *a = k_type_glyph + f.first, *b = a + f.count;
    const TypeGlyph* g = std::lower_bound(a, b, code, [](const TypeGlyph& x, unsigned c) { return x.code < c; });
    return g != b && g->code == code ? g : code == '?' ? nullptr : find_glyph(f, '?');
}

// Calls put(glyph, pen) for every letter, the pen in texels; returns where the pen ends.
template <class Put> float walk(const TypeFace& f, const std::string& text, Put put) {
    float pen = 0.0f;
    unsigned last = 0;
    for (const unsigned c : code_points(text)) {
        if (c == ' ') { pen += f.space / 16.0f; last = 0; continue; }
        const TypeGlyph* g = find_glyph(f, c);
        if (!g) continue;
        const TypeKern *k = k_type_kern + f.kern, *end = k + f.kerns;
        k = std::find_if(k, end, [&](const TypeKern& x) { return x.a == last && x.b == c; });
        if (k != end) pen += k->k / 16.0f;
        put(*g, pen);
        pen += g->adv / 16.0f;
        last = c;
    }
    return pen;
}

} // namespace

LauncherArt load_launcher_art(const fs::path& data_root, const fs::path& kit_dir) {
    LauncherArt art;
    art.wall = middle_16_9(decode(data_root / "assets" / "widescreen_menus" / "title_clean_page.jpg", 3));
    art.wall_has_title = (bool)art.wall;
    if (!art.wall) art.wall = middle_16_9(decode(kit_dir / "assets" / "ui" / "steel.jpg", 3));
    const Decoded type = decode(kit_dir / "assets" / "ui" / "type.png", 4);
    if (type.data && type.w == kTypeW && type.h == kTypeH) {
        art.letters.w = type.w;
        art.letters.h = type.h;
        art.letters.rgba.assign(type.data.get(), type.data.get() + (size_t)type.w * type.h * 4);
    }
    return art;
}

float measure_word(LauncherFace face, float cap_px, const std::string& utf8) {
    const TypeFace& f = k_type_face[(int)face];
    return walk(f, utf8, [](const TypeGlyph&, float) {}) * cap_px / f.cap;
}

LauncherWord paint_word(SDL_Renderer* renderer, const LauncherPicture& letters, LauncherFace face, float cap_px,
                        const std::string& utf8, SDL_Color top, SDL_Color bottom) {
    LauncherWord word;
    if (!letters) return word;
    const TypeFace& f = k_type_face[(int)face];
    const float k = cap_px / f.cap;                                          // pixels to a texel
    word.margin = std::ceil(f.pad * k) + 1.0f;
    word.capital = std::ceil((f.pad + 0.35f * f.cap) * k) + 1.0f;            // room for accents
    const float base = word.capital + cap_px;
    const int w = (int)std::ceil(measure_word(face, cap_px, utf8) + 2.0f * word.margin);
    const int h = (int)std::ceil(base + (0.45f * f.cap + f.pad) * k + 1.0f);
    std::vector<float> ink((size_t)w * h), dark((size_t)w * h);

    walk(f, utf8, [&](const TypeGlyph& g, float pen) {
        const float gx = word.margin + (pen + g.ox / 16.0f) * k, gy = base + g.oy / 16.0f * k;
        const auto texel = [&](float x, float y, int channel) {              // smooth between four texels of the cell
            x = std::clamp(x - 0.5f, 0.0f, g.w - 1.001f);
            y = std::clamp(y - 0.5f, 0.0f, g.h - 1.001f);
            const int ix = (int)x, iy = (int)y;
            const uint8_t* p = letters.rgba.data() + ((size_t)(g.y + iy) * kTypeW + g.x + ix) * 4 + channel;
            const float fx = x - ix, fy = y - iy;
            const float a = p[0] + (p[4] - p[0]) * fx, b = p[kTypeW * 4] + (p[kTypeW * 4 + 4] - p[kTypeW * 4]) * fx;
            return (a + (b - a) * fy) / 255.0f - 0.5f;
        };
        const int x0 = std::max(0, (int)gx), x1 = std::min(w, (int)std::ceil(gx + g.w * k));
        const int y0 = std::max(0, (int)gy), y1 = std::min(h, (int)std::ceil(gy + g.h * k));
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
            float in = 0.0f;
            for (int s = 0; s < 9; ++s) {                                    // small sizes skip texels: look at nine places
                const float sx = (x + (s % 3 * 2 + 1) / 6.0f - gx) / k, sy = (y + (s / 3 * 2 + 1) / 6.0f - gy) / k;
                in += std::clamp(texel(sx, sy, 0) * 2.0f * kTypeNear * k * 2.0f + 0.5f, 0.0f, 1.0f) / 9.0f;
            }
            const float far_ = texel((x + 0.5f - gx) / k, (y + 0.5f - gy) / k, 3) * 2.0f;      // -1 at the margin, 0 at the outline
            const float shade = std::clamp(1.0f + far_, 0.0f, 1.0f);
            float& i = ink[(size_t)y * w + x];
            float& d = dark[(size_t)y * w + x];
            i = std::max(i, in);
            d = std::max(d, 0.85f * shade * shade);
        }
    });

    std::vector<uint8_t> px((size_t)w * h * 4);
    for (int y = 0; y < h; ++y) {
        const float t = std::clamp((y + 0.5f - word.capital) / cap_px, 0.0f, 1.0f);
        const float col[3] = { top.r + (bottom.r - top.r) * t, top.g + (bottom.g - top.g) * t, top.b + (bottom.b - top.b) * t };
        for (int x = 0; x < w; ++x) {
            const size_t i = (size_t)y * w + x;
            const float a = ink[i] + dark[i] * (1.0f - ink[i]);
            if (a <= 0.0f) continue;
            for (int c = 0; c < 3; ++c) px[i * 4 + c] = (uint8_t)(col[c] * ink[i] / a + 0.5f);
            px[i * 4 + 3] = (uint8_t)(a * 255.0f + 0.5f);
        }
    }
    word.texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
    if (word.texture) {
        SDL_UpdateTexture(word.texture, nullptr, px.data(), w * 4);
        SDL_SetTextureBlendMode(word.texture, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(word.texture, SDL_SCALEMODE_NEAREST);
    }
    return word;
}

} // namespace tk::host
