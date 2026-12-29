#ifndef TK_TITLE_PC_SAVE_H
#define TK_TITLE_PC_SAVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Thrill Kill PC — Seamless Native 3-Slot Save / Load System
 *
 * Replaces PlayStation Memory Card prompts & management friction with 3
 * native atomic PC save slots (<data_dir>/saves/slot1.tksave .. slot3.tksave)
 * while preserving full fidelity with Thrill Kill's internal 8 KiB guest
 * save block (BASLUS-00752TK10*):
 *
 *  - Binary container ("TKSV" v1): 256-byte verified header (magic, version,
 *    header CRC-32, payload CRC-32, UTC timestamp, slot label, unlocked-
 *    progress summary, guest filename) + exact 8,192-byte guest save block.
 *  - Atomic writes via <slot>.tmp -> OS flush -> verified .bak rotation ->
 *    atomic replace, with automatic .bak recovery on primary corruption.
 *  - Silent one-time read-only migration from an existing valid card1.mcd
 *    into slot1.tksave (never modifies or silently formats corrupt cards).
 *  - Seamless SLUS_007.52 integration:
 *      * Boot SID 19 ("LOAD GAME DATA") bypassed by auto-loading active slot
 *        directly into guest RAM before the prompt ever renders.
 *      * Post-match SID 18 auto-save bypassed by atomically saving active
 *        slot when auto_save is enabled (+ subtle toast).
 *      * Options SID 29 ("SAVE / LOAD") routed directly to Thrill Kill's
 *        native PC Save / Load panel and popped cleanly back to Options (SID 9).
 *  - Escape hatch: TK_NATIVE_PC_SAVES=0 env var (or native_pc_saves = false)
 *    cleanly disables the PC layer for low-level legacy memory-card tests.
 * ========================================================================= */

#define TK_PC_SAVE_MAGIC_0            'T'
#define TK_PC_SAVE_MAGIC_1            'K'
#define TK_PC_SAVE_MAGIC_2            'S'
#define TK_PC_SAVE_MAGIC_3            'V'
#define TK_PC_SAVE_VERSION            1u
#define TK_PC_SAVE_HEADER_SIZE        256u
#define TK_PC_SAVE_BLOCK_SIZE         8192u
#define TK_PC_SAVE_FILE_SIZE          (TK_PC_SAVE_HEADER_SIZE + TK_PC_SAVE_BLOCK_SIZE)
#define TK_PC_SAVE_GUEST_PAYLOAD_SIZE 768u
#define TK_PC_SAVE_SLOT_COUNT         3
#define TK_PC_SAVE_LABEL_MAX          64u
#define TK_PC_SAVE_SUMMARY_MAX        64u
#define TK_PC_SAVE_GUEST_NAME_MAX     24u
#define TK_PC_SAVE_PATH_MAX           512u

#define TK_PC_SAVE_GUEST_PREFIX       "BASLUS-00752TK10"
#define TK_PC_SAVE_DEFAULT_GUEST_NAME "BASLUS-00752TK100416"
#define TK_CMD_SAVE_STATUS            "tk_save_status"

/* Verified SLUS_007.52 (tk-us-19981013-uncensored) guest addresses for save/menu bridge */
#define TK_SLUS_SAVE_ENTRY_VA         0x801B1F34u
#define TK_SLUS_SAVE_ENTRY_WORD0      0x3C02801Eu
#define TK_SLUS_SAVE_GP_BASE          0x801E6CF0u
#define TK_SLUS_SAVE_MENU_READY_VA    0x801E6D30u /* gp + 64: enables Main Menu confirm at 0x801AC924 */
#define TK_SLUS_SAVE_BACK_FLAG_VA     0x801E6D34u /* gp + 68: write 1 to pop screen stack */
#define TK_SLUS_SAVE_NEXT_SID_VA      0x801E6D38u /* gp + 72: forced next SID (negative) */
#define TK_SLUS_SAVE_STACK_DEPTH_VA   0x801E6D58u /* gp + 104: menu stack depth */
#define TK_SLUS_SAVE_SCREEN_ID_VA     0x801E6D5Cu /* gp + 108: g_front_screen_id */
#define TK_SLUS_SAVE_LAUNCH_VA        0x801E6D68u /* gp + 120: nonzero once a match is started */
#define TK_SLUS_SAVE_BOOT_TIMER_VA    0x801E6DA4u /* gp + 180: 60->0 triggers SID 19/18/20 */
#define TK_SLUS_SAVE_UNLOCK_MOV_VA    0x801E6DCCu /* gp + 220: >= 0 if ending movie pending */
#define TK_SLUS_SAVE_RET_GAME_VA      0x801E6F68u /* gp + 632: non-zero after GAME.EXE return */
#define TK_SLUS_SAVE_BUF_VA           0x801D347Cu /* 768-byte SC header + icon + payload */
#define TK_SLUS_SAVE_UNLOCK_BITS_VA   0x801E6ED8u /* character/ending unlock flags word */
#define TK_SLUS_SAVE_FLAGS_VA         0x801CA680u /* 16 bytes (4 x u32) */
#define TK_SLUS_SAVE_REC1_VA          0x801CA690u /* 40 bytes (records initials/table) */
#define TK_SLUS_SAVE_CTRL_VA          0x801CA6E4u /* 48 bytes (4P controller bindings) */
#define TK_SLUS_SAVE_REC2_VA          0x801F9E60u /* 88 bytes (character records & unlocks) */

#define TK_SLUS_SID_MAIN_MENU         0
#define TK_SLUS_SID_OPTIONS           9
#define TK_SLUS_SID_AUTOSAVE          18
#define TK_SLUS_SID_BOOT_LOAD         19
#define TK_SLUS_SID_RECORDS           20
#define TK_SLUS_SID_OPTIONS_SAVE_LOAD 29

/* Container flags stored in header */
#define TK_PC_SAVE_FLAG_MIGRATED_MCD  (1u << 0)
#define TK_PC_SAVE_FLAG_AUTO_SAVED    (1u << 1)
#define TK_PC_SAVE_FLAG_HAS_UNLOCKS   (1u << 2)

typedef enum TkPcSaveResult {
    TK_PC_SAVE_OK = 0,
    TK_PC_SAVE_ERR_DISABLED,
    TK_PC_SAVE_ERR_INVALID_ARG,
    TK_PC_SAVE_ERR_SLOT_RANGE,
    TK_PC_SAVE_ERR_EMPTY,
    TK_PC_SAVE_ERR_CORRUPT,
    TK_PC_SAVE_ERR_IO,
    TK_PC_SAVE_ERR_GUEST_NOT_READY
} TkPcSaveResult;

typedef struct TkPcSaveSlotInfo {
    int32_t  slot;                                 /* 1..3 */
    bool     occupied;                             /* true if valid save present */
    bool     corrupt;                              /* true if unreadable and no valid .bak */
    bool     unreadable;                           /* another program holds the file: it may be perfectly good */
    bool     recovered_from_backup;                /* true if auto-recovered from .bak */
    bool     migrated_from_mcd;                    /* true if migrated from legacy card1.mcd */
    bool     auto_saved;                           /* true if last write was an auto-save */
    bool     has_unlocked_data;                    /* true if unlocks/records detected */
    int64_t  timestamp_utc;                        /* Unix UTC epoch seconds */
    uint32_t payload_crc32;                        /* IEEE CRC-32 of 8,192-byte payload */
    uint32_t unlocked_mask;                        /* bits 0-9 movies, 10-12 fighters, 13-14 arenas */
    uint32_t unlocked_count;                       /* Popcount / count of unlocks */
    uint32_t records_count;                        /* always 0: the game has no such count */
    uint32_t difficulty;                           /* Guest difficulty value */
    char     guest_filename[TK_PC_SAVE_GUEST_NAME_MAX];
    char     label[TK_PC_SAVE_LABEL_MAX];
    char     summary[TK_PC_SAVE_SUMMARY_MAX];
    char     timestamp_str[32];                    /* "YYYY-MM-DD HH:MM UTC" or "Empty" */
    char     path[TK_PC_SAVE_PATH_MAX];
} TkPcSaveSlotInfo;

/* Host-to-guest RAM access callbacks (installed by tk_runtime_hooks or tests). */
typedef struct TkPcSaveGuestIo {
    uint8_t  (*read_byte)(uint32_t addr);
    uint16_t (*read_half)(uint32_t addr);
    uint32_t (*read_word)(uint32_t addr);
    void     (*write_byte)(uint32_t addr, uint8_t val);
    void     (*write_half)(uint32_t addr, uint16_t val);
    void     (*write_word)(uint32_t addr, uint32_t val);
    bool     (*menu_program_active)(void); /* NULL = unknown, trust the RAM check */
} TkPcSaveGuestIo;

/* Optional UI callbacks installed by tk_menu_provider on attach. */
typedef struct TkPcSaveUiCallbacks {
    void (*open_save_load_panel)(void);
    void (*show_toast)(const char *message, double duration_sec);
} TkPcSaveUiCallbacks;

typedef struct TkPcSaveStatus {
    bool             initialized;
    bool             native_pc_saves;
    bool             env_forced_off;
    bool             auto_save;
    int32_t          active_slot;                  /* 1..3 */
    bool             boot_autoloaded;
    bool             migrated_from_mcd;
    uint64_t         manual_save_count;
    uint64_t         manual_load_count;
    uint64_t         autosave_count;
    uint64_t         backup_recovery_count;
    uint64_t         sid19_bypasses;
    uint64_t         sid18_bypasses;
    uint64_t         sid29_intercepts;
    TkPcSaveSlotInfo slots[TK_PC_SAVE_SLOT_COUNT];
} TkPcSaveStatus;

/* Lifecycle & configuration */
void tk_pc_save_init(void);
void tk_pc_save_reset_session(void);

/* Configure data directory (saves are stored under <data_dir>/saves/slot1..3.tksave).
 * Passing NULL reverts to TK_DATA_DIR / THRILL_KILL_DATA_DIR / "./saves". */
void tk_pc_save_set_data_dir(const char *data_dir);
void tk_pc_save_get_saves_dir(char *out_buf, size_t out_cap);

/* Settings sync (TK_NATIVE_PC_SAVES=0 env var always overrides to disabled). */
void    tk_pc_save_set_enabled(bool enabled);
bool    tk_pc_save_is_enabled(void);
void    tk_pc_save_set_auto_save(bool auto_save);
bool    tk_pc_save_set_active_slot(int32_t slot);
int32_t tk_pc_save_get_active_slot(void);
/* Where the next automatic save goes: the slot the running progress came from, or the active one while it is
 * empty. 0: nowhere, the slot could not be read at the start and may hold a good save. */
int32_t tk_pc_save_get_autosave_slot(void);

/* Bridge hooks */
void tk_pc_save_set_guest_io(const TkPcSaveGuestIo *io);
void tk_pc_save_set_ui_callbacks(const TkPcSaveUiCallbacks *cbs);

/* Low-level deterministic helpers (IEEE CRC-32 & Thrill Kill 768-byte guest checksum) */
uint32_t tk_pc_save_crc32(const uint8_t *data, size_t len);
uint32_t tk_pc_save_guest_checksum(const uint8_t buf[TK_PC_SAVE_GUEST_PAYLOAD_SIZE]);

/* Direct slot file operations (slot is 1..3) */
TkPcSaveResult tk_pc_save_write_slot_raw(int32_t slot,
                                         const uint8_t block[TK_PC_SAVE_BLOCK_SIZE],
                                         const char *guest_filename,
                                         const char *label,
                                         uint32_t flags);
TkPcSaveResult tk_pc_save_read_slot_raw(int32_t slot,
                                        uint8_t out_block[TK_PC_SAVE_BLOCK_SIZE],
                                        TkPcSaveSlotInfo *out_info);
TkPcSaveResult tk_pc_save_inspect_slot(int32_t slot, TkPcSaveSlotInfo *out_info);
/* The slot as it was last read or written, without touching the disk; false: no such slot or not
 * started yet. For menus: call tk_pc_save_refresh_all_slots once when they open. */
bool           tk_pc_save_peek_slot(int32_t slot, TkPcSaveSlotInfo *out_info);
TkPcSaveResult tk_pc_save_delete_slot(int32_t slot);
void           tk_pc_save_refresh_all_slots(void);

/* Guest RAM <-> 8 KiB block pack/unpack */
bool tk_pc_save_is_slus_resident(void);
/* The game has shown its menu program since it was switched on: the console's boot is over. */
bool tk_pc_save_menu_has_run(void);
/* A player's button layout (0 own, 1..4 preset) was changed in PC Settings during a fight. The game itself brings it
 * back to its menu; this is for a save made before that, such as Save Game or Quit in the pause. */
void tk_pc_save_note_pad_layout(uint32_t player, uint32_t kind);
bool tk_pc_save_pack_from_guest(uint8_t out_block[TK_PC_SAVE_BLOCK_SIZE]);
bool tk_pc_save_unpack_to_guest(const uint8_t in_block[TK_PC_SAVE_BLOCK_SIZE]);

/* Player-facing Save / Load actions (uses live guest RAM when SLUS resident,
 * or cached live block if mid-match in GAME.EXE). */
TkPcSaveResult tk_pc_save_save_slot(int32_t slot, bool is_autosave);
TkPcSaveResult tk_pc_save_load_slot(int32_t slot);
TkPcSaveResult tk_pc_save_save_active(bool is_autosave);

/* Silent read-only migration from legacy 128 KiB PS1 card1.mcd -> slot1.tksave.
 * Returns true if a valid Thrill Kill save block was migrated. Never mutates mcd! */
bool tk_pc_save_try_migrate_mcd_file(const char *mcd_path);
bool tk_pc_save_try_migrate_mcd_image(const uint8_t *mcd_image, size_t size);

/* Transparent mirror when guest flushes a valid PS1 card containing Thrill Kill data. */
bool tk_pc_save_mirror_from_mcd_image(const uint8_t *mcd_image, size_t size);

/* Runtime VBlank & lifecycle hooks invoked from tk_runtime_hooks.c */
void tk_pc_save_on_vblank(bool slus_active);
void tk_pc_save_on_slus_entered(bool returned_from_game);
void tk_pc_save_on_savestate_loaded(bool slus_resident);
/* Anything but TK_PC_SAVE_OK: progress is not on the disk. */
TkPcSaveResult tk_pc_save_on_clean_shutdown(void);

/* Status snapshot & JSON formatter for TCP debug command "tk_save_status" */
void tk_pc_save_get_status(TkPcSaveStatus *out);
bool tk_pc_save_format_status_json(char *buf, size_t buf_cap, size_t *out_len);

/* Human-readable error string */
const char *tk_pc_save_result_str(TkPcSaveResult res);

#ifdef __cplusplus
}
#endif

#endif /* TK_TITLE_PC_SAVE_H */
