#include "tk_side_art.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

/* Compiled in psxrecomp/runtime/src/psx_window_icon.cpp. */
extern "C" unsigned char *stbi_load_from_memory(const unsigned char *buffer, int len, int *x, int *y, int *channels_in_file, int desired_channels);
extern "C" void stbi_image_free(void *retval_from_stbi_load);

namespace tksideart {
namespace {
/* Catmull-Rom over the texels around `at`, its reach scaled to the `k` texels an output pixel covers: the
 * kernel the page itself is shown with, so both sides of the join are equally sharp. */
struct Taps {
    int first = 0, near_a = 0, near_b = 0;      /* the texels under the main lobe bound the result: no ringing */
    std::vector<float> w;
};
float cr(float x) {
    x = std::fabs(x);
    return x < 1 ? (1.5f * x - 2.5f) * x * x + 1 : x < 2 ? ((2.5f - .5f * x) * x - 4) * x + 2 : 0;
}
Taps taps(double at, double k) {
    Taps t;
    t.first = (int)std::ceil(at - 2 * k - .5);
    const int last = (int)std::floor(at + 2 * k - .5);
    float sum = 0;
    t.near_a = last; t.near_b = t.first;
    for (int i = t.first; i <= last; ++i) {
        const float d = (float)((i + .5 - at) / k);
        t.w.push_back(cr(d));
        sum += t.w.back();
        if (std::fabs(d) <= 1) { t.near_a = std::min(t.near_a, i); t.near_b = std::max(t.near_b, i); }
    }
    for (float &v : t.w) v /= sum;
    return t;
}
/* The cells of a row of `count` that [a, b) lies on, by the share each has in it. */
Taps cover(double a, double b, int count) {
    Taps t;
    t.first = std::clamp((int)a, 0, count - 1);
    for (int i = t.first; i < count && (i < b || i == t.first); ++i)
        t.w.push_back((float)std::max((std::min(b, i + 1.) - std::max(a, (double)i)) / (b - a), i == t.first ? 1e-6 : 0.));
    float sum = 0;
    for (const float v : t.w) sum += v;
    for (float &v : t.w) v /= sum;
    return t;
}
/* The cells around `at` as one texel of the 1998 pages sees them: those pictures are a little soft, a texel holds
 * something of the ones beside it, too. `step` cells a texel. */
Taps soft(double at, double step, int count) {
    Taps t;
    t.first = std::clamp((int)std::ceil(at - 1.375 * step - .5), 0, count - 1);
    float sum = 0;
    for (int i = t.first; i < count && i + .5 < at + 1.375 * step; ++i) {
        t.w.push_back((float)std::clamp(1.375 - std::fabs(i + .5 - at) / step, 0., 1.));
        sum += t.w.back();
    }
    if (sum <= 0) { t.first = std::clamp((int)at, 0, count - 1); t.w = {1.f}; sum = 1; }
    for (float &v : t.w) v /= sum;
    return t;
}
/* The two cells whose middles lie around `at`. */
Taps between(double at, int count) {
    Taps t;
    const double u = std::clamp(at - .5, 0., count - 1.);
    t.first = std::clamp((int)u, 0, std::max(count - 2, 0));
    t.w = {(float)(1 - (u - t.first)), (float)(u - t.first)};
    if (count < 2) t.w = {1.f};
    return t;
}
/* The art in the page's own texels, `across` a picture width and `down` its height: as soft as the pages are, in the
 * console's 15 bits with a grain like theirs, shown as the page's are: as squares, or smooth from one to the next. */
void coarse(const uint8_t *src, int w, int h, bool mirrored, int side_w, int page_h, int across, int down, bool smooth,
            std::vector<uint8_t> &out, int &out_w, int &out_h) {
    const int half = w / 2, cols = half - 2;
    const double wide = h * (4. / 3) / across, high = (double)h / down, k = (double)h / page_h;   /* art columns, rows a texel; rows a pixel */
    const int m = std::max(1, (int)std::ceil(cols / wide)), n = std::max(1, std::min(side_w + 1, (int)(cols / k)));
    std::vector<uint8_t> texel((size_t)m * 2 * down * 3);                   /* from the join outwards, left then right */
    std::vector<Taps> cell(m);
    for (int x = 0; x < m; ++x) cell[x] = soft((x + .5) * wide, wide, cols);
    std::vector<float> mean((size_t)w * 4);
    for (int y = 0; y < down; ++y) {
        const Taps rows = soft((y + .5) * high, high, h);
        std::fill(mean.begin(), mean.end(), 0.f);
        for (size_t j = 0; j < rows.w.size(); ++j) {
            const uint8_t *p = src + (size_t)(rows.first + (int)j) * w * 4;
            const float f = rows.w[j];
            float *to = mean.data();
            for (size_t i = 0; i < mean.size(); ++i) to[i] += f * p[i];
        }
        for (int side = 0; side < 2; ++side) for (int x = 0; x < m; ++x) {
            const Taps &c = cell[x];
            float s[3] = {0, 0, 0};
            for (size_t i = 0; i < c.w.size(); ++i) {
                const int at = c.first + (int)i;
                const float *p = &mean[(size_t)((side != 0) != mirrored ? half + at : half - 1 - at) * 4];
                for (int z = 0; z < 3; ++z) s[z] += c.w[i] * p[z];
            }
            for (int z = 0; z < 3; ++z) {
                const double a = .06711056 * ((side ? across + x : -1 - x) + 23 * z) + .00583715 * (y + 41 * z), b = 52.9829189 * (a - std::floor(a));
                const float fine = s[z] * (31.f / 255), grain = .5f * std::min(fine, 1.f);      /* their black has none */
                const int v = std::min(31, (int)(fine + .5f + grain * ((float)(b - std::floor(b)) - .5f)));
                texel[((size_t)y * m * 2 + side * m + x) * 3 + z] = (uint8_t)(v << 3 | v >> 2);
            }
        }
    }
    out_w = 2 * (n + 2); out_h = page_h;
    out.assign((size_t)out_w * out_h * 4, 255);
    std::vector<Taps> at(n);
    smooth = smooth && k < wide && down < page_h;           /* a texel is larger than a pixel */
    for (int c = 0; c < n; ++c) at[c] = smooth ? between((c + .5) * k / wide, m) : cover(c * k / wide, (c + 1) * k / wide, m);
    for (int y = 0; y < out_h; ++y) {
        const double line_h = (double)down / page_h;
        const Taps rows = smooth ? between((y + .5) * line_h, down) : cover(y * line_h, (y + 1) * line_h, down);
        uint8_t *line = &out[(size_t)y * out_w * 4];
        for (int side = 0; side < 2; ++side) for (int c = 0; c < n + 2; ++c) {
            const Taps &t = at[std::min(c, n - 1)];
            float s[3] = {0, 0, 0};
            for (size_t j = 0; j < rows.w.size(); ++j) for (size_t i = 0; i < t.w.size(); ++i)
                for (int z = 0; z < 3; ++z) s[z] += rows.w[j] * t.w[i] * texel[((size_t)(rows.first + (int)j) * m * 2 + side * m + t.first + (int)i) * 3 + z];
            uint8_t *q = line + (size_t)(side ? n + 2 + c : n + 1 - c) * 4;
            for (int z = 0; z < 3; ++z) q[z] = (uint8_t)(s[z] + .5f);
        }
    }
}
}

bool fit(const uint8_t *src, int w, int h, bool mirrored, int side_w, int page_h, int across, int down, bool smooth,
         std::vector<uint8_t> &out, int &out_w, int &out_h) {
    const int half = w / 2, cols = half - 2;
    if (!src || (w & 1) || cols < 4 || h < 4) return false;
    if (side_w > 0 && page_h > 0 && across > 0 && down > 0) {
        coarse(src, w, h, mirrored, side_w, page_h, across, down, smooth, out, out_w, out_h);
        return true;
    }
    if (side_w <= 0 || page_h <= 0 || page_h >= h) {        /* nothing to make smaller */
        out.resize((size_t)w * h * 4); out_w = w; out_h = h;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) std::copy_n(src + ((size_t)y * w + (mirrored ? w - 1 - x : x)) * 4, 4, &out[((size_t)y * w + x) * 4]);
        return true;
    }
    const double k = (double)h / page_h;
    const int n = std::max(1, std::min(side_w + 1, (int)(cols / k)));
    out_w = 2 * (n + 2); out_h = page_h;
    out.assign((size_t)out_w * out_h * 4, 255);

    std::vector<Taps> col(n);
    for (int c = 0; c < n; ++c) col[c] = taps((c + .5) * k, k);
    const int reach = std::min(half, col[n - 1].first + (int)col[n - 1].w.size());      /* columns of the file that matter, a side */
    const size_t row = (size_t)reach * 2 * 4;
    std::vector<float> mean(row), lo(row), hi(row);
    for (int y = 0; y < out_h; ++y) {
        const Taps down = taps((y + .5) * k, k);
        std::fill(mean.begin(), mean.end(), 0.f);
        std::fill(lo.begin(), lo.end(), 255.f);
        std::fill(hi.begin(), hi.end(), 0.f);
        for (size_t j = 0; j < down.w.size(); ++j) {
            const int at = down.first + (int)j;
            const uint8_t *p = src + ((size_t)std::clamp(at, 0, h - 1) * w + (half - reach)) * 4;
            const float f = down.w[j];
            float *m = mean.data(), *l = lo.data(), *u = hi.data();
            if (at < down.near_a || at > down.near_b) for (size_t i = 0; i < row; ++i) m[i] += f * p[i];
            else for (size_t i = 0; i < row; ++i) { const float v = p[i]; m[i] += f * v; l[i] = v < l[i] ? v : l[i]; u[i] = v > u[i] ? v : u[i]; }
        }
        uint8_t *line = &out[(size_t)y * out_w * 4];
        for (int side = 0; side < 2; ++side) {
            const bool right = side != 0, from_right = right != mirrored;
            uint8_t *q = nullptr;
            for (int c = 0; c < n; ++c) {
                const Taps &t = col[c];
                float s[3] = {0, 0, 0}, a[3] = {255, 255, 255}, b[3] = {0, 0, 0};
                for (size_t i = 0; i < t.w.size(); ++i) {
                    const int at = t.first + (int)i, e = std::clamp(at, 0, reach - 1);
                    const size_t x = (size_t)(from_right ? reach + e : reach - 1 - e) * 4;
                    for (int z = 0; z < 3; ++z) s[z] += t.w[i] * mean[x + z];
                    if (at >= t.near_a && at <= t.near_b) for (int z = 0; z < 3; ++z) { a[z] = std::min(a[z], lo[x + z]); b[z] = std::max(b[z], hi[x + z]); }
                }
                q = line + (size_t)(right ? n + 2 + c : n + 1 - c) * 4;
                for (int z = 0; z < 3; ++z) q[z] = (uint8_t)(std::clamp(s[z], a[z], b[z]) + .5f);
            }
            for (int c = 0; c < 2; ++c) std::copy_n(q, 4, right ? q + (c + 1) * 4 : q - (c + 1) * 4);
        }
    }
    return true;
}

namespace {
struct Room { int w = 0, h = 0, across = 0, down = 0; bool smooth = false; };
bool operator==(Room a, Room b) { return a.w == b.w && a.h == b.h && a.across == b.across && a.down == b.down && a.smooth == b.smooth; }
struct Picture { std::vector<uint8_t> rgba; int w = 0, h = 0; };
struct Slot {
    std::string path;
    bool mirrored = false, made = false, fresh = false;     /* made: read at least once; fresh: `next` is newer than `now` */
    Room room;                                              /* it was made for */
    Picture now, next;
    uint64_t serial = 0;
};
constexpr int kSlots = 16;
struct Loader {
    std::mutex mu;
    std::condition_variable done;
    Slot slot[kSlots];
    Room room;
    int first = -1;                                         /* somebody waits for this one */
    bool running = false;
    uint64_t serial = 0;
};
Loader &loader() { static Loader *l = new Loader; return *l; }      /* never freed: its thread may outlive main() */

bool read(const std::string &path, bool mirrored, Room room, Picture &out) {
#if defined(__cpp_char8_t)
    std::ifstream f(std::filesystem::path(std::u8string_view(
        reinterpret_cast<const char8_t *>(path.data()), path.size())), std::ios::binary | std::ios::ate);
#else
    std::ifstream f(std::filesystem::u8path(path), std::ios::binary | std::ios::ate);
#endif
    if (!f) return false;
    const std::streamoff size = f.tellg();
    std::vector<uint8_t> raw;
    if (size > 0 && size <= (128LL << 20)) {
        f.seekg(0, std::ios::beg);
        raw.resize(static_cast<size_t>(size));
        if (!f.read(reinterpret_cast<char *>(raw.data()), size)) raw.clear();
    }
    int w = 0, h = 0, channels = 0;
    uint8_t *px = raw.empty() ? nullptr : stbi_load_from_memory(raw.data(), (int)raw.size(), &w, &h, &channels, 4);
    if (!px) return false;
    const bool ok = w <= 8192 && h <= 4096 && fit(px, w, h, mirrored, room.w, room.h, room.across, room.down, room.smooth, out.rgba, out.w, out.h);
    stbi_image_free(px);
    return ok;
}

void work() {
    Loader &l = loader();
    std::unique_lock lock(l.mu);
    for (;;) {
        int id = -1;
        const auto due = [&](int i) { return !l.slot[i].path.empty() && (!l.slot[i].made || !(l.slot[i].room == l.room)); };
        if (l.first >= 0 && due(l.first)) id = l.first;
        for (int i = 0; i < kSlots && id < 0; ++i) if (due(i)) id = i;
        if (id < 0) break;
        const std::string path = l.slot[id].path;
        const bool mirrored = l.slot[id].mirrored;
        const Room room = l.room;
        lock.unlock();
        Picture p;
        const bool ok = read(path, mirrored, room, p);
        lock.lock();
        Slot &s = l.slot[id];
        if (s.path != path || s.mirrored != mirrored) continue;     /* another file meanwhile */
        s.made = true; s.room = room;
        if (ok) { s.next = std::move(p); s.fresh = true; }
        l.done.notify_all();
    }
    l.running = false;
}
void start(Loader &l) {                                     /* mu is held */
    if (l.running) return;
    l.running = true;
    std::thread(work).detach();
}
}
}

using namespace tksideart;

extern "C" void tk_side_art_file(int id, const char *path, int mirrored) {
    if (id < 0 || id >= kSlots) return;
    Loader &l = loader();
    std::lock_guard lock(l.mu);
    Slot &s = l.slot[id];
    if (s.path == (path ? path : "") && s.mirrored == (mirrored != 0)) return;
    s = Slot{};
    s.path = path ? path : "";
    s.mirrored = mirrored != 0;
}

extern "C" void tk_side_art_room(int side_w, int page_h, int across, int down, int smooth) {
    Loader &l = loader();
    std::lock_guard lock(l.mu);
    const Room r = side_w > 0 && page_h > 0 ? Room{side_w, page_h, across, down, across > 0 && smooth} : Room{};
    if (r == l.room) return;
    l.room = r;
    start(l);
}

extern "C" int tk_side_art_get(int id, TkSideArt *out) {
    if (id < 0 || id >= kSlots || !out) return 0;
    Loader &l = loader();
    std::unique_lock lock(l.mu);
    Slot &s = l.slot[id];
    if (s.path.empty()) return 0;
    if (!s.made) {
        l.first = id;
        start(l);
        l.done.wait(lock, [&] { return s.made; });
        l.first = -1;
    }
    if (s.fresh) {
        s.fresh = false;
        s.now = std::move(s.next);
        s.next = Picture{};
        s.serial = ++l.serial;
    }
    if (s.now.rgba.empty()) return 0;
    *out = {s.now.rgba.data(), s.now.w, s.now.h, s.serial};
    return 1;
}
