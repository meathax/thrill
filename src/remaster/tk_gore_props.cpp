#include "tk_gore_props.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>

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

namespace tkgore {
namespace fs = std::filesystem;
namespace {
const PropInfo k_info[kProps] = {
#define X(name, kind, x, y, z) {#name, Meat::kind, {x, y, z}},
#include "tk_gore_props.inc"
#undef X
};
constexpr const char *kFile = "assets/gore/props.tkg";

fs::path exe_dir() {
#if defined(_WIN32)
    wchar_t w[1024];
    const DWORD n = GetModuleFileNameW(nullptr, w, 1024);
    return n && n < 1024 ? fs::path(w).parent_path() : fs::path();
#else
    std::error_code e;
    const fs::path p = fs::read_symlink("/proc/self/exe", e);
    return e ? fs::path() : p.parent_path();
#endif
}
/* The same places the other pictures are looked for. */
fs::path find() {
    std::vector<fs::path> at;
    if (const char *d = std::getenv("TK_DATA_DIR")) if (*d) at.push_back(fs::path(d));
    const fs::path exe = exe_dir();
    for (const char *up : {"", "..", "../.."}) at.push_back(exe / up);
    at.push_back(fs::path());
    std::error_code e;
    for (const fs::path &p : at) if (fs::is_regular_file(p / kFile, e)) return p / kFile;
    return {};
}
struct Reader {
    const std::vector<unsigned char> &d; size_t at = 0; bool ok = true;
    const unsigned char *take(size_t n) { if (!ok || n > d.size() - at) { ok = false; return nullptr; } const unsigned char *p = d.data() + at; at += n; return p; }
    template <class T> T get() { T v{}; if (const unsigned char *p = take(sizeof(T))) std::memcpy(&v, p, sizeof(T)); return v; }
};
struct Shared {
    std::mutex mu;
    std::shared_ptr<const PropPack> pack;
    std::string why;
    std::thread worker;
    bool asked = false;
    ~Shared() { if (worker.joinable()) worker.join(); }
};
Shared &shared() { static Shared s; return s; }
} // namespace

const PropInfo &prop_info(Prop p) { return k_info[(size_t)p < (size_t)kProps ? (size_t)p : 0]; }

bool read_props(const fs::path &path, PropPack &out, std::string &why) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { why = "missing"; return false; }
    const std::vector<unsigned char> raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    Reader r{raw};
    const auto bad = [&](const char *t) { why = t; out = PropPack{}; return false; };
    const uint32_t magic = r.get<uint32_t>(), version = r.get<uint32_t>(), props = r.get<uint32_t>(), layers = r.get<uint32_t>(), px = r.get<uint32_t>(), verts = r.get<uint32_t>(), index = r.get<uint32_t>(), pictures = r.get<uint32_t>();
    if (!r.ok || magic != 0x50474B54u || version != 1) return bad("not a prop file of this version");
    if (props > 256 || layers < 1 || layers > 128 || px < 64 || px > 2048 || (px & (px - 1)) || verts > 2000000u || index > 6000000u || pictures > layers * 3u) return bad("sizes out of range");
    out.px = (int)px; out.layers = (int)layers;
    bool seen[kProps] = {};
    for (uint32_t i = 0; i < props; ++i) {
        char name[17] = "";
        if (const unsigned char *p = r.take(16)) std::memcpy(name, p, 16);
        PropMesh m;
        m.layer = r.get<int32_t>(); m.base = r.get<int32_t>();
        for (uint32_t &v : m.first) v = r.get<uint32_t>();
        for (uint32_t &v : m.count) v = r.get<uint32_t>();
        (void)r.take(16);                            /* its size: compiled in */
        if (!r.ok || m.layer < 0 || m.layer >= (int)layers || m.base < 0 || (uint32_t)m.base > verts) return bad("damaged table");
        for (int l = 0; l < 3; ++l) if (m.count[l] % 3 || m.first[l] > index || m.count[l] > index - m.first[l]) return bad("damaged table");
        for (int k = 0; k < kProps; ++k) if (!std::strcmp(name, k_info[k].name)) { out.mesh[k] = m; seen[k] = true; }
    }
    for (const bool s : seen) if (!s) return bad("a piece is missing");
    for (TileInfo &t : out.tile) {
        t.layer = r.get<int32_t>(); t.u = r.get<float>(); t.v = r.get<float>(); (void)r.get<int32_t>();
        if (!r.ok || t.layer < 0 || t.layer >= (int)layers || !(t.u > .001f) || !(t.v > .001f) || !(t.u < 10) || !(t.v < 10)) return bad("damaged table");
    }
    if (const unsigned char *p = r.take((size_t)verts * sizeof(PropVert))) { out.verts.resize(verts); std::memcpy(out.verts.data(), p, (size_t)verts * sizeof(PropVert)); }
    if (const unsigned char *p = r.take((size_t)index * 2)) { out.index.resize(index); std::memcpy(out.index.data(), p, (size_t)index * 2); }
    if (!r.ok) return bad("cut short");
    for (const PropMesh &m : out.mesh) for (int l = 0; l < 3; ++l) for (uint32_t i = m.first[l]; i < m.first[l] + m.count[l]; ++i) if ((uint32_t)m.base + out.index[i] >= verts) return bad("damaged mesh");
    const size_t one = (size_t)px * px;
    out.colour.assign(one * layers * 4, 0); out.detail.assign(one * layers * 4, 128);
    for (uint32_t i = 0; i < pictures; ++i) {
        const uint32_t layer = r.get<uint32_t>(), kind = r.get<uint32_t>(), at = r.get<uint32_t>(), size = r.get<uint32_t>();
        if (!r.ok || layer >= layers || kind > 2 || at > raw.size() || size > raw.size() - at) return bad("damaged picture table");
        int w = 0, h = 0, n = 0;
        unsigned char *p = stbi_load_from_memory(raw.data() + at, (int)size, &w, &h, &n, 3);
        if (!p) return bad("damaged picture");
        const bool fits = w == (int)px && h == (int)px;
        unsigned char *c = out.colour.data() + one * layer * 4, *d = out.detail.data() + one * layer * 4;
        if (fits) for (size_t k = 0; k < one; ++k) {
            if (kind == 0) { c[k * 4] = p[k * 3]; c[k * 4 + 1] = p[k * 3 + 1]; c[k * 4 + 2] = p[k * 3 + 2]; }
            else if (kind == 1) { d[k * 4] = p[k * 3]; d[k * 4 + 1] = p[k * 3 + 1]; d[k * 4 + 2] = p[k * 3 + 2]; }
            else { d[k * 4 + 3] = p[k * 3]; c[k * 4 + 3] = p[k * 3 + 1]; }
        }
        stbi_image_free(p);
        if (!fits) return bad("damaged picture");
    }
    return true;
}

std::shared_ptr<const PropPack> prop_pack(std::string *why) {
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    if (!s.asked) {
        s.asked = true; s.why = "loading";
        if (s.worker.joinable()) s.worker.join();
        s.worker = std::thread([&s] {
            auto p = std::make_shared<PropPack>();
            std::string why_ = "missing";
            const fs::path path = find();
            const bool ok = !path.empty() && read_props(path, *p, why_);
            std::lock_guard<std::mutex> k(s.mu);
            if (ok) { s.pack = p; s.why.clear(); } else { s.why = why_; std::fprintf(stdout, "thrillkill gore: %s: %s. Pieces are not drawn.\n", kFile, why_.c_str()); }
        });
    }
    if (why) *why = s.why;
    return s.pack;
}
void prop_pack_reload() { Shared &s = shared(); std::lock_guard<std::mutex> l(s.mu); if (s.asked && s.why != "loading") { s.asked = false; s.pack.reset(); } }

} // namespace tkgore
