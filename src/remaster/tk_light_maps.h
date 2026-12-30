/*
 * tk_light_maps.h — material maps of the HD texture pack, read off the render
 * thread. PACK/materials/index.txt lists `KEY class relief`; KEY_n.png holds
 * normal x, normal y (up), height, occlusion; KEY_m.png roughness, metal,
 * skin, emission; KEY_d.png the painted light to take out (128 = none).
 * KEY_a.png, where there is one, is the bare surface itself: complete, evenly
 * lit, with what it reflects (rgb), at a size of its own.
 * Small packs: KEY_n.png is a WebP that holds n, m and d as nine grey planes
 * under each other; KEY_d.png is there only where it has openings.
 */
#ifndef TK_LIGHT_MAPS_H
#define TK_LIGHT_MAPS_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tklight {

struct MapInfo { bool known = false; float relief = 0; std::string kind; };
struct MapSet { uint64_t key = 0; int w = 0, h = 0, aw = 0, ah = 0; std::vector<uint8_t> n, m, d, a; };   /* RGBA, RGBA, R, RGBA */

class MapLoader {
public:
    MapLoader();
    ~MapLoader();
    /* The pack's folder, or null. A new folder drops what was read. */
    void open(const char *pack);
    MapInfo info(uint64_t key) const;
    void halve(bool on);                     /* small screens and small cards: finished surfaces at half size from now on */
    void request(uint64_t key);              /* decoded by a worker             */
    bool take(MapSet &out);                  /* one finished set, never waits   */
    size_t size() const;                     /* textures listed in the index    */
private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace tklight
#endif /* TK_LIGHT_MAPS_H */
