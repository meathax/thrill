#include "tk_pack_files.h"

#include <cstdio>
#include <filesystem>
#include <mutex>
#include <unordered_map>

#include "../../psxrecomp/runtime/include/gpu_hd_textures.h"
#include "tk_layer_files.h"

namespace {
#include "tk_hud_faces.inc"
struct Arena { int stage; uint32_t upload, palette; };
constexpr Arena k_arena[] = {
    {12, 0x84fce462, 0x2d4974fd}, {8, 0xef59be1a, 0x1af8c9df}, {13, 0xff19c38d, 0x7b5cacfc}, {14, 0x0a1a7424, 0x63e03082}, {5, 0x68b7fff4, 0x4b32362e},
    {11, 0x60e45368, 0x6295603a}, {4, 0x0e6e730f, 0x2b67b4e6}, {6, 0x74102fad, 0x410ed918}, {9, 0x7ee52299, 0xc8e853c4}, {10, 0x76195c28, 0xf881009a}};
constexpr uint32_t kChromePalette = 0xdc014aea;
constexpr uint32_t k_word[tkpack::kWordCount] = {
    0x8fc90ae2, /* Begin     (SPRITES_tim081) */
    0x8f92e178, /* demo      (SPRITES_tim082) */
    0x7f161668, /* WIN       (SPRITES_tim083) */
    0x9ae637a1, /* Round     (SPRITES_tim114) */
    0x92ba61a5, /* Continue  (SPRITES_tim110) */
    0xdd3a1812, /* Game Over (SPRITES_tim111) */
    0xdc459a40, /* Rematch   (SPRITES_tim113) */
    0xd4832a78, /* yes       (SPRITES_tim115) */
    0xe986b272, /* no        (SPRITES_tim112) */
};
constexpr uint32_t k_digit[10] = {
    0x0b85b2c2, 0x19881cf0, 0x7f732515, 0xe6b7c289, 0xb371342b,
    0xe42cabc9, 0xc2287eaa, 0x596e4c37, 0x9231c2d8, 0x138e8092,
};
constexpr uint32_t k_mode_word[5] = {
    0x00000202, /* 0 Arcade   */
    0x00000204, /* 1 Versus   */
    0x00000203, /* 2 Team     */
    0x00000205, /* 3 Practice */
    0x00000204, /* 4 Versus   */
};
}

std::string tkpack::file(uint32_t upload, uint32_t palette) {
    namespace fs = std::filesystem;
    static std::mutex mu; static std::string root; static std::unordered_map<uint64_t, std::string> known;
    GpuHdTextureDiag g{}; gpu_hd_textures_get_diag(&g);
    if (!g.root || !*g.root) return {};
    std::lock_guard<std::mutex> l(mu);
    if (root != g.root) { root = g.root; known.clear(); }
    const uint64_t key = (uint64_t)upload << 32 | palette;
    if (const auto i = known.find(key); i != known.end()) return i->second;
    char name[40]; std::snprintf(name, sizeof name, "%08x-%08x.png", upload, palette);
    std::string at; std::error_code e;
    for (const char *sub : {"", "SLUS-00752-texture-replacements"}) if (const fs::path p = fs::u8path(root) / sub / name; fs::is_regular_file(p, e)) { at = tklayer::utf8(p); break; }
    return known[key] = at;
}
std::string tkpack::face(int i) { return i >= 0 && i < kFaces ? file(k_faces[i][0], k_faces[i][1]) : std::string(); }
std::string tkpack::arena(int stage) { for (const Arena &a : k_arena) if (a.stage == stage) return file(a.upload, a.palette); return {}; }
std::string tkpack::logo() { return file(0x4048aa9d, 0x4f5ac33f); }
std::string tkpack::word(Word w) { return w >= 0 && w < kWordCount ? file(k_word[w], kChromePalette) : std::string(); }
std::string tkpack::digit(int d) { return d >= 0 && d < 10 ? file(k_digit[d], kChromePalette) : std::string(); }
std::string tkpack::mode_word(int mode) { return mode >= 0 && mode < 5 ? file(k_mode_word[mode], kChromePalette) : std::string(); }
