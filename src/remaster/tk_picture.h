/* A picture file unpacked by what is in it, whatever its name: WebP, or what stb_image reads (PNG, JPEG).
 * Both libraries are in the runtime; WebP's decoder came with the texture packs. */
#ifndef TK_PICTURE_H
#define TK_PICTURE_H
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

extern "C" {
unsigned char *stbi_load_from_memory(const unsigned char *buffer, int len, int *x, int *y, int *channels_in_file, int desired_channels);
void stbi_image_free(void *retval_from_stbi_load);
int WebPGetInfo(const uint8_t *data, size_t size, int *w, int *h);
uint8_t *WebPDecodeRGBA(const uint8_t *data, size_t size, int *w, int *h);
uint8_t *WebPDecodeRGB(const uint8_t *data, size_t size, int *w, int *h);
void WebPFree(void *p);
}

namespace tkpic {
struct Free { void (*f)(void *) = nullptr; void operator()(unsigned char *p) const { f(p); } };
using Data = std::unique_ptr<unsigned char, Free>;

inline bool is_webp(const void *raw, size_t size) { return size >= 12 && !std::memcmp(raw, "RIFF", 4) && !std::memcmp((const char *)raw + 8, "WEBP", 4); }
/* channels: 1 (of a grey picture), 3 or 4. Null: not a picture, or larger than any of ours. */
inline Data load(const void *raw, size_t size, int channels, int &w, int &h) {
    w = h = 0;
    if (!raw || !size || size > (size_t)128 << 20) return Data(nullptr);
    const uint8_t *b = (const uint8_t *)raw;
    if (!is_webp(raw, size)) { int n = 0; return Data(stbi_load_from_memory(b, (int)size, &w, &h, &n, channels), Free{stbi_image_free}); }
    if (!WebPGetInfo(b, size, &w, &h) || w <= 0 || h <= 0 || (int64_t)w * h > (int64_t)64 << 20) return Data(nullptr);
    Data p(channels == 4 ? WebPDecodeRGBA(b, size, &w, &h) : WebPDecodeRGB(b, size, &w, &h), Free{WebPFree});
    if (p && channels == 1) for (size_t i = 0, n = (size_t)w * (size_t)h; i < n; ++i) p.get()[i] = p.get()[i * 3 + 1];
    return p;
}
} // namespace tkpic
#endif
