/*
 * tk_upscale.h — the plain C door between the game (OpenGL, clang/MinGW) and
 * NVIDIA DLSS / AMD FSR (Direct3D 12, Visual C++ only).
 *
 * tk_upscale.dll owns a small Direct3D 12 device on the card OpenGL draws with.
 * The pictures are shared: OpenGL writes colour, depth and motion, signals the
 * fence, tk_up_run() lets the upscaler work on the card and signals back.
 * Nothing is copied through memory and the processor never waits for the card.
 *
 * The game loads the DLL at run time. Without it, or on a card it cannot use,
 * the game keeps its own way of putting the picture together.
 *
 * All pictures are top-down (row 0 is the top), as Direct3D has them.
 */
#ifndef TK_UPSCALE_H
#define TK_UPSCALE_H
#include <stdint.h>
#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TK_UP_ABI 1
#define TK_UP_TEXT 160

enum { TK_UP_DLSS = 1, TK_UP_FSR = 2 };
/* How much smaller than the window the world is drawn: 1, 1.5, 1.7, 2, 3 */
enum { TK_UP_NATIVE = 0, TK_UP_QUALITY, TK_UP_BALANCED, TK_UP_PERFORMANCE, TK_UP_ULTRA_PERFORMANCE };
/* Pictures of a session */
enum { TK_UP_COLOUR = 0, TK_UP_DEPTH, TK_UP_MOTION, TK_UP_OUT, TK_UP_PICTURES };

typedef struct TkUpProbe {
    int32_t dlss, fsr;                       /* 1: can be used here */
    char dlss_why[TK_UP_TEXT], fsr_why[TK_UP_TEXT];      /* else why not, for the player */
} TkUpProbe;

typedef struct TkUpMake {
    int32_t kind, quality;
    int32_t in_w, in_h, out_w, out_h;
    int32_t has_luid;
    uint8_t luid[8];                         /* GL_DEVICE_LUID_EXT */
} TkUpMake;

typedef struct TkUpShared {
    void *picture[TK_UP_PICTURES];           /* NT handles of the textures: RGBA16F, R32F, RG16F, RGBA16F. The caller closes them. */
    uint64_t bytes[TK_UP_PICTURES];
    void *fence;                             /* NT handle of the fence. The caller closes it. */
    char name[64];                           /* what does the work, e.g. "DLSS 310.9.16", "FSR 3.1.5" */
} TkUpShared;

typedef struct TkUpFrame {
    uint64_t ready, done;                    /* fence values: OpenGL signals the first, waits for the second */
    float jitter_x, jitter_y;                /* how far the picture is shifted, in its own pixels, y down */
    float dt_ms, fov_y;                      /* fov in radians */
    int32_t reset;
} TkUpFrame;

typedef struct TkUp TkUp;

typedef int32_t (*TkUpAbiFn)(void);
/* Slow (asks the driver): off the render thread. dir: folder of the vendors' DLLs. */
typedef void (*TkUpProbeFn)(const wchar_t *dir, TkUpProbe *out);
/* Slow: off the render thread. Null when it cannot be done; why says it for the player. One session at a time. */
typedef TkUp *(*TkUpOpenFn)(const wchar_t *dir, const TkUpMake *make, TkUpShared *out, char why[TK_UP_TEXT]);
/* Render thread. 0: nothing was started, OpenGL must not wait for `done`. */
typedef int32_t (*TkUpRunFn)(TkUp *up, const TkUpFrame *frame);
/* Waits until the card is done with the session. OpenGL must have let go of the pictures. */
typedef void (*TkUpCloseFn)(TkUp *up);

/* Depth the caller writes: this over the metres along the view axis, 0 where there is nothing. */
#define TK_UP_NEAR 0.05f

#ifdef __cplusplus
}
#endif
#endif
