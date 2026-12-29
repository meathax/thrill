#ifndef TK_RUNTIME_HOOKS_H
#define TK_RUNTIME_HOOKS_H

#include "tk_image_registry.h"
#include "tk_memcard_safe.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Thrill Kill (USA Full Uncensored 1998-10-13 / tk-us-19981013-uncensored / SLUS-00752)
 * Runtime Execution, Overlay Invalidation & Memory Card Safety Hooks
 *
 * Verified addresses & binary contracts (direct static RE of SLUS_007.52 & GAME.EXE):
 *   SLUS_007.52 : load 0x801A0000, size 0x47000, entry 0x801B1F34
 *     -> Exec(GAME.EXE) call site : 0x801AD89C (jal 0x801B2000, a0=0x8000F810)
 *     -> Exec BIOS stub           : 0x801B2000 (A0(0x43))
 *   GAME.EXE    : load 0x80010000, size 0x8F800, entry 0x800665E0
 *     -> Return-to-SLUS sequence  : 0x8001F0E0..0x8001F150 (jal 0x800799C8, a0=0x8019F810)
 *     -> Exec BIOS stub           : 0x800799C8 (A0(0x43))
 *     -> Shared overlay slot      : [0x800EEC90, 0x800F4650) (22,976 bytes; max KAPE.BIN 22,576)
 *     -> Overlay literal pointer  : *(0x8006669C) == 0x800EEC90
 *     -> Heap start after slot    : *(0x8009F658) == 0x800F4650 (init @ 0x8001ED84)
 *     -> State globals            : g_kill_loader_state=0x8009FA00, g_game_mode=0x800BE6F8
 *     -> PRACTICE.BIN loader site : 0x8001BD98 (func 0x8001BD34, jal 0x80079BF8 @ 0x8001BDA4)
 *     -> K*.BIN loader site       : 0x80016748 (func 0x80016650, jal 0x80079BF8 @ 0x8001675C)
 *     -> Byte-copy memcpy         : 0x80079BF8 (copies overlays WITHOUT calling FlushCache!)
 *     -> Overlay discriminator    : *(u32 *)0x800EEC90 in [0x04..0x0F]
 * ========================================================================= */

#define TK_PLUGIN_ID_RUNTIME_HOOKS      "thrillkill.runtime-hooks"
#define TK_CMD_COVERAGE_EXPORT          "tk_coverage"

/* Resident EXE geometry (tk-us-19981013-uncensored / SLUS-00752) */
#define TK_SLUS_LOAD_ADDR               0x801A0000u
#define TK_SLUS_PAYLOAD_SIZE            0x00047000u
#define TK_SLUS_ENTRY_PC                0x801B1F34u
#define TK_SLUS_EXEC_CALLSITE_PC        0x801AD89Cu
#define TK_SLUS_EXEC_RETURN_RA          0x801AD8A4u
#define TK_SLUS_EXEC_STUB_PC            0x801B2000u
#define TK_SLUS_EXEC_HDR_ADDR           0x8000F810u

#define TK_GAME_LOAD_ADDR               0x80010000u
#define TK_GAME_PAYLOAD_SIZE            0x0008F800u
#define TK_GAME_ENTRY_PC                0x800665E0u
#define TK_GAME_RETURN_SEQ_PC           0x8001F0E0u
#define TK_GAME_EXEC_CALLSITE_PC        0x8001F14Cu
#define TK_GAME_EXEC_RETURN_RA          0x8001F154u
#define TK_GAME_EXEC_STUB_PC            0x800799C8u
#define TK_GAME_EXEC_HDR_ADDR           0x8019F810u

/* Shared overlay slot & loader geometry in GAME.EXE */
#define TK_OVERLAY_SLOT_VA              0x800EEC90u
#define TK_OVERLAY_SLOT_PHYS            0x000EEC90u
#define TK_OVERLAY_SLOT_END_VA          0x800F4650u
#define TK_OVERLAY_SLOT_END_PHYS        0x000F4650u
#define TK_OVERLAY_SLOT_MAX_BYTES       (TK_OVERLAY_SLOT_END_VA - TK_OVERLAY_SLOT_VA) /* 0x59C0 = 22976 */
#define TK_OVERLAY_LITERAL_PTR_VA       0x8006669Cu
#define TK_GAME_KILL_LOADER_STATE_VA    0x8009FA00u
#define TK_GAME_MODE_VA                 0x800BE6F8u

#define TK_OVL_PRACTICE_FUNC_PC         0x8001BD34u
#define TK_OVL_PRACTICE_COPY_SETUP_PC   0x8001BD98u
#define TK_OVL_PRACTICE_MEMCPY_CALL_PC  0x8001BDA4u
#define TK_OVL_PRACTICE_MEMCPY_RA       0x8001BDACu
#define TK_OVL_PRACTICE_FIRST_ENTRY_PC  0x800EF634u

#define TK_OVL_KILL_FUNC_PC             0x80016650u
#define TK_OVL_KILL_COPY_SETUP_PC       0x80016748u
#define TK_OVL_KILL_MEMCPY_CALL_PC      0x8001675Cu
#define TK_OVL_KILL_MEMCPY_RA           0x80016764u

#define TK_GAME_MEMCPY_PC               0x80079BF8u

/* Verified 4-byte overlay discriminator words at *(u32 *)0x800EEC90 */
#define TK_OVL_ID_KTOR                  0x04u
#define TK_OVL_ID_KJES                  0x05u
#define TK_OVL_ID_KDOM                  0x06u
#define TK_OVL_ID_KDOC                  0x07u
#define TK_OVL_ID_KAPE                  0x08u
#define TK_OVL_ID_KIMP                  0x09u
#define TK_OVL_ID_KCNT                  0x0Au
#define TK_OVL_ID_KCAN                  0x0Bu
#define TK_OVL_ID_KDMN                  0x0Cu
#define TK_OVL_ID_KHAF                  0x0Du
#define TK_OVL_ID_KFIR                  0x0Eu
#define TK_OVL_ID_PRACTICE              0x0Fu

#define TK_RUNTIME_EVENT_LOG_CAP        64u

typedef enum TkOverlayLoaderSource {
    TK_OVL_SOURCE_UNKNOWN       = 0,
    TK_OVL_SOURCE_PRACTICE_SITE = 1, /* 0x8001BD98 / ra=0x8001BDAC */
    TK_OVL_SOURCE_KILL_SITE     = 2, /* 0x80016748 / ra=0x80016764 */
    TK_OVL_SOURCE_VBLANK_WATCH  = 3, /* Guard-word drift fallback */
    TK_OVL_SOURCE_SAVESTATE     = 4  /* Post-restore rescan */
} TkOverlayLoaderSource;

typedef struct TkExecTransitionEvent {
    uint64_t    seq;
    uint32_t    vblank;
    TkProgramId from_program;
    TkProgramId to_program;
    uint32_t    callsite_pc;
    uint32_t    target_entry_pc;
    uint32_t    load_addr;
    uint32_t    payload_size;
    uint64_t    new_generation;
    bool        digest_matched;
} TkExecTransitionEvent;

typedef struct TkOverlayLoadEvent {
    uint64_t              seq;
    uint32_t              vblank;
    TkOverlayLoaderSource source;
    TkProgramId           previous_overlay;
    TkProgramId           new_overlay;
    uint32_t              overlay_id_word;
    uint32_t              dst_va;
    uint32_t              copied_bytes;
    uint32_t              invalidated_bytes;
    uint32_t              stale_tail_bytes;
    uint32_t              caller_ra;
    uint64_t              generation;
    bool                  sha256_matched;
    char                  sha256_hex[TK_SHA256_HEX_LEN];
} TkOverlayLoadEvent;

typedef struct TkRuntimeMemcardHookStats {
    bool       codec_installed;
    bool       slots_bound[TK_MC_SLOT_COUNT];
    TkMcState  slot_state[TK_MC_SLOT_COUNT];
    uint64_t   load_inspections[TK_MC_SLOT_COUNT];
    uint64_t   atomic_commits[TK_MC_SLOT_COUNT];
    uint64_t   rejected_corrupt[TK_MC_SLOT_COUNT];
    uint64_t   rejected_readonly[TK_MC_SLOT_COUNT];
    uint64_t   io_errors[TK_MC_SLOT_COUNT];
    TkMcResult last_result[TK_MC_SLOT_COUNT];
} TkRuntimeMemcardHookStats;

typedef struct TkRuntimeCoverageSnapshot {
    char                      revision_id[TK_REVISION_ID_MAX];
    TkProgramId               active_resident_program;
    TkProgramId               active_overlay_program;
    uint32_t                  active_overlay_id_word;
    uint32_t                  active_overlay_size;
    uint64_t                  active_resident_generation;
    uint64_t                  active_overlay_generation;
    char                      active_overlay_sha256[TK_SHA256_HEX_LEN];
    bool                      active_overlay_digest_verified;

    /* Transition & invalidation telemetry */
    uint64_t                  vblank_count;
    uint64_t                  exec_transitions;
    uint64_t                  slus_to_game_count;
    uint64_t                  game_to_slus_count;
    uint64_t                  overlay_loads;
    uint64_t                  overlay_stale_tail_invalidations;
    uint64_t                  overlay_unknown_writes;
    uint64_t                  savestate_reloads;

    /* Native vs interpreter execution counters (live psxrecomp + registry) */
    uint64_t                  native_instructions;
    uint64_t                  interpreted_instructions;
    uint64_t                  missed_instructions;
    uint64_t                  overlay_native_dispatches;
    uint64_t                  overlay_interp_dispatches;
    uint64_t                  overlay_stale_blocked;
    uint32_t                  overlay_loader_loads;
    uint32_t                  overlay_loader_invalidations;
    uint32_t                  overlay_loader_revalidations;
    uint64_t                  dirty_ram_blocks;
    uint64_t                  dirty_ram_insns;

    /* Memory card safe-commit summary */
    TkRuntimeMemcardHookStats memcard;
} TkRuntimeCoverageSnapshot;

/* Lifecycle & override installation */
bool tk_runtime_hooks_init(void);
void tk_runtime_hooks_reset(void);
bool tk_runtime_hooks_install_overrides(void);

/* GAME.EXE runs; false: the menu program, or neither has started yet. */
bool tk_runtime_hooks_fight_program_active(void);

/* 4-byte overlay ID (0x04..0x0F) <-> TkProgramId mapping */
TkProgramId tk_runtime_hooks_program_from_overlay_id(uint32_t overlay_id_word);

/* Core transition & overlay-copy handlers (invoked by hooks & unit tests) */
bool tk_runtime_hooks_on_exec_transition(TkProgramId to_program,
                                         uint32_t callsite_pc,
                                         uint32_t target_entry_pc,
                                         uint32_t load_addr,
                                         uint32_t payload_size,
                                         const uint8_t *opt_payload_bytes);

bool tk_runtime_hooks_on_overlay_copy(uint32_t dst_va,
                                      uint32_t copied_bytes,
                                      uint32_t caller_ra,
                                      TkOverlayLoaderSource source,
                                      const uint8_t *opt_copied_bytes);

void tk_runtime_hooks_on_vblank(void);
void tk_runtime_hooks_on_savestate_loaded(void);

/* Registry & event log access */
TkImageRegistry *tk_runtime_hooks_registry(void);
size_t           tk_runtime_hooks_get_overlay_events(TkOverlayLoadEvent *out,
                                                     size_t max_events,
                                                     uint64_t *out_total);

/* Structured coverage telemetry & shutdown export */
void tk_runtime_hooks_get_coverage(TkRuntimeCoverageSnapshot *out);
bool tk_runtime_hooks_export_coverage_json(char *buf,
                                           size_t buf_cap,
                                           size_t *out_len);
bool tk_runtime_hooks_write_coverage_report(const char *path);

/* Safe memory card persistence bridge (tk_memcard_safe <-> psxrecomp memcard) */
TkMcResult tk_runtime_hooks_memcard_bind(const char *base_profiles_dir,
                                         const char *profile_name,
                                         const char *revision_key,
                                         const char *disposable_cache_dir,
                                         const char *savestate_dir);
void       tk_runtime_hooks_memcard_install_codec(void);
TkMcResult tk_runtime_hooks_memcard_on_flush(int slot_index,
                                             const uint8_t *image,
                                             size_t size);
void       tk_runtime_hooks_memcard_get_stats(TkRuntimeMemcardHookStats *out);
TkMemcardSlot *tk_runtime_hooks_memcard_slot(int slot_index);
bool       tk_runtime_hooks_memcard_inspect(int slot_index,
                                            TkMcInspection *out_ins,
                                            bool *out_loaded);
bool       tk_runtime_hooks_memcard_is_dirty(int slot_index);
TkMcResult tk_runtime_hooks_memcard_format(int slot_index,
                                           bool confirmed,
                                           uint8_t *out_image,
                                           size_t out_cap);
TkMcResult tk_runtime_hooks_memcard_restore_backup(int slot_index,
                                                   int backup_index,
                                                   bool confirmed,
                                                   uint8_t *out_image,
                                                   size_t out_cap);
void       tk_runtime_hooks_memcard_set_importing(bool importing);

#ifdef __cplusplus
}
#endif

#endif /* TK_RUNTIME_HOOKS_H */
