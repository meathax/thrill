/* tk_warning_pages.c - B on the warning leads to PLEASE SWITCH THE POWER OFF ON YOUR CONSOLE,
 * and B or Esc back again.
 *
 * SLUS_007.52 shows both with 0x801A1D00 (picture, buffer, mode, sound). Declining the warning
 * left that function, darkened the screen for the two seconds the next picture took from the disc,
 * and called it once more in a mode that waits for ever. Here the warning's own loop goes on: its
 * decline branch still makes its sound, but then returns to the top of the loop instead of the
 * exit, and the picture under it is changed between two frames. The same branch leads back.
 *
 * If a picture cannot be read or is not the known one, everything goes as in 1998.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../input/tk_prompt_vram_plugin.h"
#include "tk_match_profile.h"

#include "cpu_state.h"
#include "crc32.h"
#include "func_override.h"
#include "gpu_render.h"
#include "gpu_vram_dirty.h"
#include "mod_plugins.h"
#if __has_include(<SDL3/SDL.h>)
#include <SDL3/SDL.h>
#else
#include <SDL.h>
#endif

enum {
    POLL_PADS = 0x801A1C28, AFTER_POLL = 0x801A1E48,        /* called by the loop, and where it goes on */
    SOUND_END = 0x801A3EE0, AFTER_DECLINE = 0x801A1EFC,     /* the last call of the decline branch */
    LOOP = 0x801A1E38, SHOW_STILL = 0x801A1D00,
    HELD = 0x801E6F38, PRESSED = 0x801E6F74,                /* of both pads, as the loop reads them */
    CIRCLE = 0x20,
    PICTURE = 0x80120000, W = 512, H = 480, SKIP = 16 * W * 2, FILE_BYTES = 512 * 512 * 2
};

bool tk_warning_pages_off(void);
uint16_t *gpu_get_vram_ptr(void);               /* gpu.c: the console's own copy, 1024 wide */

static uint16_t *s_page[2];                     /* the warning, and what declining it shows */
static bool s_off;                              /* the second one is up */
static bool s_esc;
static uint64_t s_polled;

static bool load(int i) {
    static const char *const path[2] = { "PSXDATA/FRONT/STILLS/WARNING.PSX", "PSXDATA/FRONT/STILLS/SWITCH.PSX" };
    static const uint32_t crc[2] = { TK_STILL_WARNING_CRC32, TK_STILL_SWITCH_CRC32 };
    if (s_page[i]) return true;
    uint32_t size = 0;
    uint8_t *file = (uint8_t *)malloc(FILE_BYTES);
    uint16_t *page = (uint16_t *)malloc(W * H * 2);
    if (file && page && psx_mod_read_disc_file(path[i], file, FILE_BYTES, &size) && size == FILE_BYTES &&
        crc32_compute(file + SKIP, W * H * 2) == crc[i]) {
        memcpy(page, file + SKIP, W * H * 2);
        s_page[i] = page;
        page = NULL;
    }
    free(file);
    free(page);
    return s_page[i] != NULL;
}

/* As the console's own upload does it: first into its copy, which is what reading back returns, then to the renderer. */
static void show(bool off) {
    uint16_t *vram = gpu_get_vram_ptr();
    gr_vram_upload_begin(0, 0, W, H);
    for (int y = 0; y < H; ++y) memcpy(vram + y * 1024, s_page[off] + y * W, W * 2);
    gpu_vram_dirty_mark_rows(0, H);
    gr_vram_upload_commit(0, 0, W, H, s_page[off]);
    (void)tk_prompt_vram_on_upload(0, 0, W, H);         /* the buttons on the warning */
    if (off) tk_prompt_vram_show_back();
    s_off = off;
}

/* The loop belongs to the warning: its file is still where the game loaded it. */
static bool on_warning(void) {
    if (tk_match_active() || !load(0) || !load(1)) return false;
    for (uint32_t i = 0; i < W; i += 2) {
        const uint16_t *p = s_page[0] + 240 * W + i;
        if (psx_mod_read_word(PICTURE + SKIP + (240u * W + i) * 2u) != (p[0] | (uint32_t)p[1] << 16)) return false;
    }
    return true;
}

/* Runs every frame of the loop. While the second picture is up only B, or Esc, means anything. */
static int on_poll(CPUState *cpu) {
    if (cpu->gpr[31] != AFTER_POLL || !s_off || tk_match_active()) return 0;
    func_override_call_original(cpu);
    int n = 0;
    const bool *keys = SDL_GetKeyboardState(&n);
    const bool esc = keys && n > SDL_SCANCODE_ESCAPE && keys[SDL_SCANCODE_ESCAPE];
    const uint64_t now = SDL_GetTicks();
    const bool fresh = esc && !s_esc && now - s_polled < 250u;  /* not the Esc that closed PC SETTINGS */
    s_esc = esc;
    s_polled = now;
    tk_prompt_vram_show_back();                         /* another device, or a loaded state */
    psx_mod_write_word(HELD, 0u);
    psx_mod_write_word(PRESSED, (psx_mod_read_word(PRESSED) & CIRCLE) | (fresh ? CIRCLE : 0u));
    return 1;
}

static int on_sound_end(CPUState *cpu) {
    if (cpu->gpr[31] != AFTER_DECLINE || !on_warning()) return 0;
    show(!s_off);
    s_esc = true;                                       /* let go of it first */
    s_polled = SDL_GetTicks();
    cpu->gpr[31] = LOOP;
    return 0;
}

static void on_reset(void) { s_off = false; }

/* A state saved on one of the two pictures: the screen says which. */
static void on_state(void) {
    uint16_t line[W];
    s_off = false;
    if (psx_mod_read_word(SHOW_STILL) != 0x27BDFFC0u || !on_warning()) return;
    gr_vram_transfer_out(0, 240, W, 1, line);
    s_off = !memcmp(line, s_page[1] + 240 * W, sizeof line);
}

/* Is the second picture up? (The kit's linker asks for this file by this name.) */
bool tk_warning_pages_off(void) { return s_off; }

PSX_MOD_CONSTRUCTOR(tk_register_warning_pages) {
    static const uint32_t poll[4] = { 0x27BDFFE0u, 0xAFB20018u, 0x00009021u, 0x3C02801Fu };
    static const uint32_t end[4] = { 0x27BDFFE8u, 0x3C02801Fu, 0x2442B5C0u, 0x00042080u };
    (void)func_override_add_guarded("tk.warning.poll", POLL_PADS, on_poll, poll, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.warning.back", SOUND_END, on_sound_end, end, 4, FO_CREDIT_SELF);
    func_override_install();
    (void)psx_mod_register_session_reset_plugin("tk.warning", on_reset);
    (void)psx_mod_register_savestate_plugin("tk.warning", on_state);
}
