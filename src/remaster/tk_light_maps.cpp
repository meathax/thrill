#include "tk_light_maps.h"

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <unordered_map>

#include "tk_picture.h"

namespace tklight {
namespace fs = std::filesystem;

struct MapLoader::Impl {
    mutable std::mutex mu;
    std::condition_variable cv;
    std::string pack;
    fs::path dir;
    std::unordered_map<uint64_t, MapInfo> index;
    std::deque<uint64_t> todo;
    std::deque<MapSet> done;
    uint32_t round = 0;                      /* bumped by open(): stale results are dropped */
    bool quit = false;
    std::atomic<bool> half{false};
    std::vector<std::thread> workers;

    static std::vector<char> bytes(const fs::path &p) {
        std::ifstream f(p, std::ios::binary);
        return f ? std::vector<char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()) : std::vector<char>();
    }
    static bool image(const std::vector<char> &raw, int channels, int &w, int &h, std::vector<uint8_t> &out) {
        int iw = 0, ih = 0;
        const auto px = tkpic::load(raw.data(), raw.size(), channels, iw, ih);
        const bool ok = px && iw > 0 && ih > 0 && iw <= 4096 && ih <= 4096 && (!w || (iw == w && ih == h));
        if (ok) { w = iw; h = ih; out.assign(px.get(), px.get() + (size_t)iw * (size_t)ih * (size_t)channels); }
        return ok;
    }
    static bool image(const fs::path &p, int channels, int &w, int &h, std::vector<uint8_t> &out) { return image(bytes(p), channels, w, h, out); }
    /* A WebP as KEY_n.png is the sheet of the small packs: the planes of n, of m and of d under each other in grey. */
    static bool sheet(const std::vector<char> &raw, MapSet &s) {
        constexpr int kPlanes = 9;
        int w = 0, h = 0;
        const auto px = tkpic::load(raw.data(), raw.size(), 1, w, h);
        if (!px || w > 4096 || h % kPlanes || h / kPlanes > 4096) return false;
        const size_t one = (size_t)w * (size_t)(h / kPlanes);
        s.w = w; s.h = h / kPlanes;
        s.n.resize(one * 4); s.m.resize(one * 4); s.d.assign(px.get() + one * 8, px.get() + one * 9);
        for (size_t c = 0; c < 4; ++c) {
            const uint8_t *n = px.get() + one * c, *m = n + one * 4;
            for (size_t i = 0; i < one; ++i) { s.n[i * 4 + c] = n[i]; s.m[i * 4 + c] = m[i]; }
        }
        return true;
    }
    static bool maps(const fs::path &at, const std::string &name, MapSet &s) {
        const std::vector<char> n = bytes(at / (name + "n.png"));
        const fs::path d = at / (name + "d.png");
        if (!tkpic::is_webp(n.data(), n.size())) return image(n, 4, s.w, s.h, s.n) && image(at / (name + "m.png"), 4, s.w, s.h, s.m) && image(d, 1, s.w, s.h, s.d);
        if (!sheet(n, s)) return false;
        std::error_code e;
        return !fs::is_regular_file(d, e) || image(d, 1, s.w, s.h, s.d);      /* kept exact where there are openings */
    }
    static void shrink(int &w, int &h, std::vector<uint8_t> &px) {
        const int nw = w / 2, nh = h / 2;
        if (nw < 8 || nh < 8) return;
        std::vector<uint8_t> out((size_t)nw * (size_t)nh * 4);
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x)
                for (int c = 0; c < 4; ++c) {
                    const uint8_t *p = &px[((size_t)(2 * y) * (size_t)w + (size_t)(2 * x)) * 4 + (size_t)c];
                    out[((size_t)y * (size_t)nw + (size_t)x) * 4 + (size_t)c] = (uint8_t)((p[0] + p[4] + p[(size_t)w * 4] + p[(size_t)w * 4 + 4] + 2) / 4);
                }
        px.swap(out); w = nw; h = nh;
    }
    /* A wire fence is metal, the leaflets tied to it are not: as steel they mirrored the night and hung there black. Paper and boards
     * are where hardly any opening lies near. */
    static void papers(MapSet &s) {
        constexpr int kNear = 12;
        const int w = s.w, h = s.h;
        if (s.d.size() != (size_t)w * (size_t)h || s.m.size() != s.d.size() * 4) return;
        std::vector<uint32_t> sum((size_t)(w + 1) * (size_t)(h + 1));
        const auto add = [&](const auto &on) { for (int y = 0; y < h; ++y) { uint32_t row = 0; for (int x = 0; x < w; ++x) { row += on((size_t)y * (size_t)w + (size_t)x) ? 1u : 0u; sum[(size_t)(y + 1) * (size_t)(w + 1) + (size_t)x + 1] = sum[(size_t)y * (size_t)(w + 1) + (size_t)x + 1] + row; } } };
        const auto share = [&](int x, int y) {
            const int x0 = std::max(x - kNear, 0), y0 = std::max(y - kNear, 0), x1 = std::min(x + kNear + 1, w), y1 = std::min(y + kNear + 1, h); const size_t p = (size_t)(w + 1);
            return (float)(sum[(size_t)y1 * p + (size_t)x1] + sum[(size_t)y0 * p + (size_t)x0] - sum[(size_t)y0 * p + (size_t)x1] - sum[(size_t)y1 * p + (size_t)x0]) / (float)((x1 - x0) * (y1 - y0)); };
        std::vector<uint8_t> core(s.d.size());
        add([&](size_t i) { return s.d[i] > 0; });
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) core[(size_t)y * (size_t)w + (size_t)x] = share(x, y) > .94f;
        add([&](size_t i) { return core[i] != 0; });
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { const size_t i = (size_t)y * (size_t)w + (size_t)x; if (s.d[i] && share(x, y) > 0) { s.m[i * 4] = std::max<uint8_t>(s.m[i * 4], 200); s.m[i * 4 + 1] = 0; } }
    }
    void work() {
        std::unique_lock<std::mutex> l(mu);
        for (;;) {
            cv.wait(l, [&] { return quit || !todo.empty(); });
            if (quit) return;
            const uint64_t key = todo.front();
            const uint32_t mine = round;
            const fs::path at = dir;
            const auto what = index.find(key);
            const bool fence = what != index.end() && what->second.kind == "fence";
            todo.pop_front();
            l.unlock();
            MapSet s;
            s.key = key;
            char name[40];
            std::snprintf(name, sizeof name, "%08x-%08x_", (unsigned)(key >> 32), (unsigned)key);
            if (!maps(at, name, s)) { s.w = s.h = 0; s.n.clear(); s.m.clear(); s.d.clear(); }
            else if (!image(at / (std::string(name) + "a.jpg"), 4, s.aw, s.ah, s.a)) { s.aw = s.ah = 0; image(at / (std::string(name) + "a.png"), 4, s.aw, s.ah, s.a); }
            if (fence && s.w) papers(s);
            if (half && !s.a.empty()) shrink(s.aw, s.ah, s.a);
            l.lock();
            if (mine == round) done.push_back(std::move(s));
        }
    }
};

MapLoader::MapLoader() : d_(new Impl) {}
MapLoader::~MapLoader() {
    { std::lock_guard<std::mutex> l(d_->mu); d_->quit = true; }
    d_->cv.notify_all();
    for (std::thread &t : d_->workers) t.join();
}
void MapLoader::open(const char *pack) {
    const std::string p = pack ? pack : "";
    {
        std::lock_guard<std::mutex> l(d_->mu);
        if (p == d_->pack) return;
        d_->pack = p; ++d_->round;
        d_->index.clear(); d_->todo.clear(); d_->done.clear(); d_->dir.clear();
        if (p.empty()) return;
        std::error_code e;
        const fs::path root = fs::u8path(p);
        for (const fs::path &c : {root / "materials", root.parent_path() / "materials"}) if (fs::is_regular_file(c / "index.txt", e)) { d_->dir = c; break; }
        if (d_->dir.empty()) return;
        std::ifstream f(d_->dir / "index.txt");
        std::string key, kind;
        for (float relief; f >> key >> kind >> relief;) {
            const size_t dash = key.find('-');
            if (dash != 8 || key.size() != 17 || !(relief >= 0) || relief > 16) continue;
            const uint64_t k = (std::strtoull(key.substr(0, 8).c_str(), nullptr, 16) << 32) | std::strtoull(key.substr(9).c_str(), nullptr, 16);
            d_->index[k] = {true, relief, kind};
        }
    }
    if (d_->workers.empty()) {
        const unsigned n = std::max(2u, std::min(6u, std::thread::hardware_concurrency() / 4));
        for (unsigned i = 0; i < n; ++i) d_->workers.emplace_back([this] { d_->work(); });
    }
}
MapInfo MapLoader::info(uint64_t key) const {
    std::lock_guard<std::mutex> l(d_->mu);
    const auto i = d_->index.find(key);
    return i == d_->index.end() ? MapInfo{} : i->second;
}
size_t MapLoader::size() const { std::lock_guard<std::mutex> l(d_->mu); return d_->index.size(); }
void MapLoader::halve(bool on) { d_->half = on; }
void MapLoader::request(uint64_t key) {
    { std::lock_guard<std::mutex> l(d_->mu); if (!d_->index.count(key)) return; d_->todo.push_back(key); }
    d_->cv.notify_one();
}
bool MapLoader::take(MapSet &out) {
    std::lock_guard<std::mutex> l(d_->mu);
    if (d_->done.empty()) return false;
    out = std::move(d_->done.front());
    d_->done.pop_front();
    return true;
}
} // namespace tklight
