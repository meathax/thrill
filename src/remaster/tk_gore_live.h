/*
 * tk_gore_live.h — owner of the live Ultra Gore layer (emulation thread).
 *
 * Guest function hooks feed confirmed contacts to tkgore::Director, posed
 * geometry to the simulation, and seal one frame per drawn page. All guest
 * access is read-only. The only guest-visible act is declining to draw stock
 * blood sprites whose replacement is on screen.
 */
#ifndef TK_GORE_LIVE_H
#define TK_GORE_LIVE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct CPUState;

/* Forwarded by the presentation provider, which owns these guest hooks. */
void tk_gore_live_on_mesh_master(struct CPUState *cpu, uint32_t model);
void tk_gore_live_on_flip(struct CPUState *cpu);

/* Forwarded by title glue. ultra: saved choice. shown: Remaster presentation. */
void tk_gore_live_set_mode(int ultra, int shown);
void tk_gore_live_on_savestate_loaded(void);
void tk_gore_live_on_session_reset(void);

/* 1 = effects active. Otherwise reason gets a short text ("" = not selected). */
int tk_gore_live_active(char *reason, size_t cap);
/* Counts the game's own round resets, whatever the Gore choice is. */
uint32_t tk_gore_live_round_serial(void);
/* CPU + GPU milliseconds measured for the last completed frame. */
float tk_gore_live_cost_ms(void);
/* One JSON object, for the debug server and tests. */
int tk_gore_live_status(char *out, int cap);

#ifdef __cplusplus
}
#endif
#endif /* TK_GORE_LIVE_H */
