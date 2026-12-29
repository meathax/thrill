/* What the window-resolution layers (tk_hud_render.cpp, tk_menu_render.cpp) share:
 * pictures read and unpacked off the render thread, and where assets/ is. */
#ifndef TK_LAYER_FILES_H
#define TK_LAYER_FILES_H
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../../psxrecomp/runtime/third_party/stb_image.h"   /* compiled in psx_window_icon.cpp */

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace tklayer {
namespace fs = std::filesystem;
struct Pixels { std::vector<unsigned char> d; int w = 0, h = 0, n = 4; };
inline std::string utf8(const fs::path &p) { const auto s = p.u8string(); return std::string(reinterpret_cast<const char *>(s.data()), s.size()); }

class Files {
public:
    ~Files() { { std::lock_guard<std::mutex> l(mu_); quit_ = true; } cv_.notify_all(); if (t_.joinable()) t_.join(); }
    void ask(int id, fs::path p, int channels = 4) {
        std::lock_guard<std::mutex> l(mu_);
        if (!t_.joinable()) t_ = std::thread([this] { run(); });
        todo_.push_back({id, channels, std::move(p)}); cv_.notify_all();
    }
    /* A picture that could not be read arrives empty. */
    bool get(int &id, Pixels &p) {
        std::lock_guard<std::mutex> l(mu_);
        if (done_.empty()) return false;
        id = done_.front().first; p = std::move(done_.front().second); done_.pop_front(); return true;
    }
private:
    struct Job { int id, channels; fs::path path; };
    void run() {
        for (;;) {
            Job q;
            { std::unique_lock<std::mutex> l(mu_); cv_.wait(l, [this] { return quit_ || !todo_.empty(); }); if (quit_) return; q = std::move(todo_.front()); todo_.pop_front(); }
            Pixels p; p.n = q.channels;
            std::vector<unsigned char> raw;
#if defined(_WIN32)
            FILE *f = _wfopen(q.path.c_str(), L"rb");
#else
            FILE *f = std::fopen(q.path.c_str(), "rb");
#endif
            if (f) {
                std::fseek(f, 0, SEEK_END); const long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
                if (n > 0 && n < 64 << 20) { raw.resize((size_t)n); if (std::fread(raw.data(), 1, raw.size(), f) != raw.size()) raw.clear(); }
                std::fclose(f);
            }
            int c = 0;
            if (!raw.empty()) if (unsigned char *px = stbi_load_from_memory(raw.data(), (int)raw.size(), &p.w, &p.h, &c, q.channels)) { p.d.assign(px, px + (size_t)p.w * (size_t)p.h * (size_t)q.channels); stbi_image_free(px); }
            std::lock_guard<std::mutex> l(mu_);
            done_.push_back({q.id, std::move(p)});
        }
    }
    std::mutex mu_; std::condition_variable cv_; std::thread t_; bool quit_ = false;
    std::deque<Job> todo_; std::deque<std::pair<int, Pixels>> done_;
};

/* A loop from tools/remaster/fire: 8 x 8 pictures, cut into the layers of an array texture.
 * One channel is the glow and gets smaller copies, three are the motion. False: not such a loop. */
constexpr int kLoopSide = 8, kLoop = kLoopSide * kLoopSide;
template <class Gl> bool loop_layers(Gl &g, const Pixels &p, unsigned &tex) {
    const int w = p.w / kLoopSide, h = p.h / kLoopSide;
    if (p.d.empty() || w < 8 || h < 8 || p.w % kLoopSide || p.h % kLoopSide || (p.n != 1 && p.n != 3)) return false;
    const unsigned kind = 0x8C1A, format = p.n == 1 ? 0x1903 : 0x1907;      /* 2D array; red, rgb */
    if (!tex) g.GenTextures(1, &tex);
    g.ActiveTexture(0x84C0); g.BindTexture(kind, tex);
    g.TexImage3D(kind, 0, p.n == 1 ? 0x8229 : 0x8051, w, h, kLoop, 0, format, 0x1401, nullptr);
    g.PixelStorei(0x0CF5, 1); g.PixelStorei(0x0CF2, p.w);
    for (int i = 0; i < kLoop; ++i) g.TexSubImage3D(kind, 0, 0, 0, i, w, h, 1, format, 0x1401, p.d.data() + ((size_t)(i / kLoopSide) * h * p.w + (size_t)(i % kLoopSide) * w) * (size_t)p.n);
    g.PixelStorei(0x0CF5, 4); g.PixelStorei(0x0CF2, 0);
    g.TexParameteri(kind, 0x2801, p.n == 1 ? 0x2703 : 0x2601); g.TexParameteri(kind, 0x2800, 0x2601);
    g.TexParameteri(kind, 0x2802, 0x2901); g.TexParameteri(kind, 0x2803, 0x812F);
    if (p.n == 1) g.GenerateMipmap(kind);
    g.BindTexture(kind, 0);
    return true;
}
/* The folder that holds `file` (as "assets/hud/hud.png"), looked for where the other art is. */
inline fs::path asset_dir(const char *file) {
    std::vector<fs::path> at;
    if (const char *d = std::getenv("TK_DATA_DIR")) if (*d) at.push_back(fs::path(d));
    fs::path exe;
#if defined(_WIN32)
    wchar_t w[1024]; const DWORD n = GetModuleFileNameW(nullptr, w, 1024); if (n && n < 1024) exe = fs::path(w).parent_path();
#else
    std::error_code le; exe = fs::read_symlink("/proc/self/exe", le).parent_path();
#endif
    for (const char *up : {"", "..", "../.."}) at.push_back(exe / up);
    at.push_back(fs::path());
    std::error_code e;
    for (const fs::path &p : at) if (fs::is_regular_file(p / file, e)) return (p / file).parent_path();
    return {};
}
} // namespace tklayer
#endif
