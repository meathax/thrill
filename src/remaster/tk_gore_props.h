/*
 * tk_gore_props.h — the sculpted organs, bones and flesh of Ultra Gore, and the
 * loader that reads them off the render thread (assets/gore/props.tkg, written
 * by tools/remaster/gore_props/pack.py; the layout is described there).
 *
 * Names, kinds and sizes are compiled in, so the simulation does the same with
 * or without the file. Without it the pieces are simply not drawn.
 */
#ifndef TK_GORE_PROPS_H
#define TK_GORE_PROPS_H

#include "tk_gore_pieces.h"
#include "tk_gore_sim.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace tkgore {

struct PropInfo { const char *name; Meat kind; V3 half; };       /* half extents in metres */
const PropInfo &prop_info(Prop p);

enum class Tile : uint8_t { Gut, Meat, Fat, Sinew, Count };
constexpr int kTiles = (int)Tile::Count;

struct PropVert { float p[3]; uint32_t n, t; uint16_t uv[2]; };   /* 10:10:10:2 signed, tangent w = side */
static_assert(sizeof(PropVert) == 24, "prop vertex stride");
struct PropMesh { int32_t base = 0; uint32_t first[3] = {}, count[3] = {}; int layer = 0; };
struct TileInfo { int layer = 0; float u = .1f, v = .1f; };       /* metres one repeat covers */
struct PropPack {
    int px = 0, layers = 0;
    std::vector<PropVert> verts;
    std::vector<uint16_t> index;
    PropMesh mesh[kProps];
    TileInfo tile[kTiles];
    /* px * px * layers * 4: colour (screen encoded) and skin tone | normal xy, roughness, occlusion. */
    std::vector<uint8_t> colour, detail;
};

/* Reads and checks one file. False and a reason when it is not usable. */
bool read_props(const std::filesystem::path &path, PropPack &out, std::string &why);
/* Starts a worker the first time; null until it is done, or when there is no
 * usable file (`why` then says so). Dropping the result frees the memory. */
std::shared_ptr<const PropPack> prop_pack(std::string *why = nullptr);
void prop_pack_reload();

} // namespace tkgore
#endif /* TK_GORE_PROPS_H */
