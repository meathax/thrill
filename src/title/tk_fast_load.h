#ifndef TK_TITLE_FAST_LOAD_H
#define TK_TITLE_FAST_LOAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Thrill Kill (USA Full Uncensored / SLUS-00752) — Instant Resident Loader
 *
 * Serves all 379 non-STR disc files (~19.6 MiB total) directly from a
 * psxrecomp verified resident pack through DMA-equivalent RAM writes, while
 * collapsing redundant loading-bar VSync waits and keeping all 14 .STR FMV
 * streams and CD-DA audio tracks on the authentic hardware path.
 *
 * Automatically bypassed when:
 *   - PC SETTINGS -> System -> Fast Loading is disabled (Original)
 *   - Faithful Mode is active
 *   - Automated frame-pinned capture mode (--capture-out) is active without
 *     explicit TK_FAST_LOAD=1 opt-in
 *   - TK_FAST_LOAD=0 environment override is set
 *
 * In an online match none of these counts: it is always on, on every PC, with
 * the drive at 4x for the films. The room asks tk_fast_load_pack_complete()
 * before the start; a PC that cannot answer yes does not play.
 * ============================================================================ */

#define TK_PLUGIN_ID_FAST_LOAD "thrillkill.fast-load"
#define TK_CMD_FAST_LOAD       "tk_fast_load"

/* Verified guest addresses in SLUS_007.52 and GAME.EXE (SLUS-00752 1998-10-13) */
#define TK_FL_SLUS_CD_START_ADDR   0x801AFB70u
#define TK_FL_GAME_CD_START_ADDR   0x80013108u
#define TK_FL_SLUS_WAIT_BAR_ADDR   0x801ADE98u
#define TK_FL_GAME_WAIT_BAR_ADDR   0x80063BB0u
#define TK_FL_GAME_PRECOMPUTE_ADDR 0x800418B4u
#define TK_FL_GAME_UNPACK_ADDR     0x8006DB6Cu
#define TK_FL_GAME_VAB_TRANS_ADDR  0x8008A2BCu
#define TK_FL_SLUS_BU_INIT_ADDR    0x801C5EC4u
#define TK_FL_MAX_FILE_ID          393u

typedef struct TkFastLoadStats {
    bool     initialized;
    bool     overrides_installed;
    bool     enabled;
    bool     faithful_mode;
    bool     effective;
    bool     pack_ready;
    bool     cd_speed_accelerated;
    uint32_t pack_file_count;
    double   prepare_ms;
    uint64_t slus_served;
    uint64_t game_served;
    uint64_t slus_declined;
    uint64_t game_declined;
    uint64_t slus_wait_skipped;
    uint64_t game_wait_skipped;
    uint64_t game_precompute_uncharged;
    uint64_t game_unpack_uncharged;
    uint64_t game_vab_instant;
    uint64_t slus_bu_init_skipped;
    uint64_t bytes_served;
    uint64_t spu_bytes_uploaded;
} TkFastLoadStats;

/* Optional injectable host ABI for deterministic synthetic unit tests. */
typedef struct TkFastLoadHostOps {
    uint8_t  (*read_byte)(uint32_t addr);
    void     (*write_byte)(uint32_t addr, uint8_t value);
    void     (*write_half)(uint32_t addr, uint16_t value);
    uint32_t (*read_word)(uint32_t addr);
    void     (*write_word)(uint32_t addr, uint32_t value);
    int      (*dma_write_ram)(uint32_t addr, const void *data, uint32_t bytes, int lba);
    int      (*spu_upload)(uint32_t spu_addr, uint32_t guest_src, uint32_t bytes, int stop_after);
    uint32_t (*call_guest_uncharged)(struct CPUState *cpu, uint32_t fn, uint32_t ra,
                                     uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                     uint32_t budget_cycles, int *charged);
    const uint8_t *(*find_lba)(uint32_t lba, uint32_t bytes, uint32_t *out_file_idx);
    void     (*record_event)(const char *op, uint32_t file_idx, uint32_t lba, uint32_t bytes, int served);
    int      (*capture_requested)(void);
    int      (*netplay_active)(void);
    int      (*game_started)(void);
    int      (*pc_save_enabled)(void);
    void     (*set_disc_speed)(int divisor, int instant_rate);
} TkFastLoadHostOps;

bool tk_fast_load_init(void);
bool tk_fast_load_install_overrides(void);
void tk_fast_load_on_activate(void);
void tk_fast_load_on_session_reset(void);
void tk_fast_load_on_savestate_loaded(void);
void tk_fast_load_on_vblank(void);
/* All files are in memory, prepared now if need be. Emulation thread. */
bool tk_fast_load_pack_complete(void);
/* From a hook at a fixed place of the game's program; does nothing outside a match. */
void tk_fast_load_pin_match_disc_speed(void);

void tk_fast_load_set_enabled(bool enabled);
void tk_fast_load_set_faithful_mode(bool faithful);
bool tk_fast_load_is_effective(void);

void tk_fast_load_get_stats(TkFastLoadStats *out_stats);
bool tk_fast_load_format_status_json(char *buf, size_t buf_cap, size_t *out_len);

/* Synthetic testing helpers (safe no-ops unless explicitly invoked by tests). */
struct CPUState;
void tk_fast_load_set_host_ops_for_test(const TkFastLoadHostOps *ops);
void tk_fast_load_reset_for_test(void);
int  tk_fast_load_invoke_slus_start_for_test(struct CPUState *cpu);
int  tk_fast_load_invoke_game_start_for_test(struct CPUState *cpu);
int  tk_fast_load_invoke_slus_wait_for_test(struct CPUState *cpu);
int  tk_fast_load_invoke_game_wait_for_test(struct CPUState *cpu);
int  tk_fast_load_invoke_game_precompute_for_test(struct CPUState *cpu);
int  tk_fast_load_invoke_game_unpack_for_test(struct CPUState *cpu);
int  tk_fast_load_invoke_game_vab_trans_for_test(struct CPUState *cpu);
int  tk_fast_load_invoke_slus_bu_init_for_test(struct CPUState *cpu);

#ifdef __cplusplus
}
#endif

#endif /* TK_TITLE_FAST_LOAD_H */
