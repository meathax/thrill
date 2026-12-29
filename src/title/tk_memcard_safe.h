#ifndef TK_MEMCARD_SAFE_H
#define TK_MEMCARD_SAFE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Thrill Kill Atomic Journaled PlayStation Memory Card Persistence
 *
 * Architectural contract (THRILL_KILL_PC_PLAN.md Section 10):
 * - Wraps standard 128 KiB (131072-byte) PlayStation memory card images per
 *   slot (slot 0..1), isolated per revision_key and profile_name.
 * - Cleanly separated from experimental save states and disposable cache dirs.
 * - Validates PS1 memory card header ("MC" magic at 0x0000, block 0 XOR
 *   checksum at 0x007F, directory frames 1..15 XOR checksums and block states)
 *   WITHOUT modifying guest save IDs, save payloads, or game checksums.
 * - Atomic journaled commit:
 *     card.mcr.tmp -> FlushFileBuffers/fsync -> rotating backups (.bak1..bak3)
 *     -> atomic replace of card.mcr.
 * - NEVER silently formats a corrupt, unformatted, or read-only card.
 * - Explicit backup detection and confirmation-gated restore helper.
 * ========================================================================= */

#define TK_MC_IMAGE_SIZE      131072u /* 128 KiB */
#define TK_MC_FRAME_SIZE      128u
#define TK_MC_FRAME_COUNT     1024u
#define TK_MC_BLOCK_SIZE      8192u
#define TK_MC_DATA_BLOCKS     15u
#define TK_MC_SLOT_COUNT      2
#define TK_MC_MAX_BACKUPS     3
#define TK_MC_PATH_MAX        1024u

typedef enum TkMcState {
    TK_MC_VALID       = 0, /* Formatted valid card with 1..14 used blocks     */
    TK_MC_BLANK       = 1, /* Formatted valid card with 0 used blocks         */
    TK_MC_UNFORMATTED = 2, /* 128 KiB uniform 0x00/0xFF (unformatted factory) */
    TK_MC_CORRUPT     = 3, /* Wrong size, bad magic, bad XOR, or bad dir link */
    TK_MC_MISSING     = 4, /* Card file does not exist on disk                */
    TK_MC_READ_ONLY   = 5, /* Existing card is read-only / non-writable       */
    TK_MC_FULL        = 6  /* Formatted valid card with all 15 blocks in use  */
} TkMcState;

typedef enum TkMcResult {
    TK_MC_OK                        = 0,
    TK_MC_ERR_INVALID_ARG           = -1,
    TK_MC_ERR_INVALID_PATH          = -2,
    TK_MC_ERR_PATH_NOT_ISOLATED     = -3,
    TK_MC_ERR_IO                    = -4,
    TK_MC_ERR_READ_ONLY             = -5,
    TK_MC_ERR_CORRUPT               = -6,
    TK_MC_ERR_UNFORMATTED           = -7,
    TK_MC_ERR_MISSING               = -8,
    TK_MC_ERR_NO_VALID_BACKUP       = -9,
    TK_MC_ERR_CONFIRMATION_REQUIRED = -10,
    TK_MC_ERR_SLOT_OUT_OF_RANGE     = -11
} TkMcResult;

typedef struct TkMcSlotPaths {
    char card_dir[TK_MC_PATH_MAX];
    char card_path[TK_MC_PATH_MAX];
    char tmp_path[TK_MC_PATH_MAX];
    char backup_paths[TK_MC_MAX_BACKUPS][TK_MC_PATH_MAX];
} TkMcSlotPaths;

typedef struct TkMcInspection {
    TkMcState state;             /* Primary state (incl. MISSING / READ_ONLY) */
    TkMcState image_state;       /* Pure content state of bytes on disk       */
    bool      file_exists;
    bool      is_read_only;
    bool      header_magic_ok;
    bool      header_checksum_ok;
    bool      dir_checksums_ok;
    bool      has_stale_tmp;     /* Leftover card.mcr.tmp from crashed write  */
    uint32_t  bad_dir_mask;      /* Bit (frame-1) set for bad frames 1..15    */
    uint32_t  used_blocks;       /* 0..15 occupied data blocks                */
    uint32_t  free_blocks;       /* 0..15 free data blocks                    */
    uint64_t  file_size;
    int       available_backups; /* Number of valid backups among .bak1..bak3 */
    bool      backup_valid[TK_MC_MAX_BACKUPS];
    int       best_backup_index; /* 1..3 for newest valid backup, or 0 if none*/
} TkMcInspection;

typedef struct TkMemcardSlot {
    int            slot_index;   /* 0 or 1                                    */
    char           profile_name[128];
    char           revision_key[128];
    TkMcSlotPaths  paths;
    TkMcState      state;
    TkMcInspection last_inspection;
    bool           loaded;
    bool           read_only;
    bool           dirty;
    uint8_t        image[TK_MC_IMAGE_SIZE];
} TkMemcardSlot;

/* Compute standard PS1 128-byte frame XOR checksum over bytes [0x00..0x7E]. */
uint8_t tk_memcard_frame_xor(const uint8_t frame[TK_MC_FRAME_SIZE]);

/* Pure read-only validation of an in-memory 128 KiB PlayStation card image.
 * Never alters guest save IDs, payloads, or checksums. */
TkMcState tk_memcard_classify_image(const uint8_t *data,
                                    size_t size,
                                    TkMcInspection *out_info);

/* Produce a clean freshly formatted 128 KiB PS1 card image in memory. */
void tk_memcard_format_image(uint8_t out_image[TK_MC_IMAGE_SIZE]);

/* Construct isolated slot paths:
 *   <base_profiles_dir>/<profile_name>/cards/<revision_key>/slot<N>/card.mcr
 * Rejects path traversal and unsafe directory names (e.g. cache/savestates). */
TkMcResult tk_memcard_build_paths(const char *base_profiles_dir,
                                  const char *profile_name,
                                  const char *revision_key,
                                  int slot_index,
                                  TkMcSlotPaths *out_paths);

/* Verify card_dir does not overlap with disposable cache or save state dirs. */
TkMcResult tk_memcard_check_path_isolation(const char *card_dir,
                                           const char *disposable_cache_dir,
                                           const char *savestate_dir);

/* Stateless inspection of an on-disk card path (and companion .tmp / .bakN).
 * Never creates, repairs, or modifies any file on disk. */
TkMcResult tk_memcard_inspect_paths(const TkMcSlotPaths *paths,
                                    TkMcInspection *out_info);

/* Open/bind a memory card slot on disk WITHOUT silently formatting on
 * MISSING, UNFORMATTED, CORRUPT, or READ_ONLY states.
 * - On VALID / BLANK / FULL: loads image into slot->image, returns TK_MC_OK.
 * - On READ_ONLY: loads image if readable, sets slot->read_only = true,
 *   returns TK_MC_OK with slot->state == TK_MC_READ_ONLY (writes rejected).
 * - On MISSING / UNFORMATTED / CORRUPT: sets slot->state and last_inspection
 *   (including valid backup availability), leaves disk untouched, returns
 *   TK_MC_OK so caller can inspect slot->state and take explicit action. */
TkMcResult tk_memcard_open_slot(TkMemcardSlot *slot,
                                const char *base_profiles_dir,
                                const char *profile_name,
                                const char *revision_key,
                                int slot_index);

/* Re-inspect the bound slot on disk (e.g. after external corruption or chmod). */
TkMcResult tk_memcard_refresh_slot(TkMemcardSlot *slot);

/* Atomically commit a validated 128 KiB card image to the bound slot:
 *   1. Reject if slot or on-disk target is read-only.
 *   2. Reject if new_image is corrupt or wrong size (never destroys good card).
 *   3. Write card.mcr.tmp + FlushFileBuffers/fsync.
 *   4. If existing live card.mcr is known-good (VALID/BLANK/FULL), rotate
 *      .bak2->.bak3, .bak1->.bak2, copy live card.mcr -> .bak1 atomically.
 *   5. Atomically replace card.mcr with card.mcr.tmp.
 * On success, copies new_image into slot->image (byte-for-byte unchanged). */
TkMcResult tk_memcard_commit_image(TkMemcardSlot *slot,
                                   const uint8_t *new_image,
                                   size_t size);

/* Sector-level RAM read/write helpers (for PS1 SIO integration) + atomic flush. */
TkMcResult tk_memcard_read_sector(const TkMemcardSlot *slot,
                                  uint32_t sector,
                                  uint8_t out_frame[TK_MC_FRAME_SIZE]);
TkMcResult tk_memcard_write_sector(TkMemcardSlot *slot,
                                   uint32_t sector,
                                   const uint8_t frame[TK_MC_FRAME_SIZE]);
TkMcResult tk_memcard_flush_slot(TkMemcardSlot *slot);

/* Explicitly format the bound slot to a clean blank PS1 card.
 * Requires user_confirmed == true; rejects read-only cards. */
TkMcResult tk_memcard_format_slot(TkMemcardSlot *slot, bool user_confirmed);

/* Explicitly restore the bound slot from a known-good backup (.bak1..bak3).
 * - backup_index == 0 selects the newest valid backup automatically.
 * - backup_index 1..3 restores that specific backup slot.
 * - Requires user_confirmed == true; rejects read-only cards; never overwrites
 *   valid backups with a corrupt live card. */
TkMcResult tk_memcard_restore_backup(TkMemcardSlot *slot,
                                     int backup_index,
                                     bool user_confirmed);

const char *tk_memcard_state_str(TkMcState state);

#ifdef __cplusplus
}
#endif

#endif /* TK_MEMCARD_SAFE_H */
