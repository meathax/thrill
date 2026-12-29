#ifndef PSX_TITLE_SHADOW_H
#define PSX_TITLE_SHADOW_H

#include <stdint.h>

/* SLUS-00752 draws overlapping POLY_FT4s under each fighter. The dark
 * gradient is in the 48x48 texture, even with white vertex modulation.
 * Match its CLUT, subtractive page and UVs independently of pose and tint. */
static inline int psx_title_is_fighter_blob(uint32_t cmd, uint32_t uv0, uint32_t uv1,
                                           uint32_t uv2, uint32_t uv3) {
    return (cmd >> 24) == 0x2eu && uv0 == 0x7c60b640u && uv1 == 0x00ccb66fu &&
           (uv2 & 0xffffu) == 0xe540u && (uv3 & 0xffffu) == 0xe56fu;
}

#ifdef __cplusplus
extern "C"
#endif
int psx_title_suppress_fighter_blobs(void);

#endif
