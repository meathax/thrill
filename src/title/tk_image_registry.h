#ifndef TK_IMAGE_REGISTRY_H
#define TK_IMAGE_REGISTRY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Measured USA NTSC Full Uncensored revision (1998-10-13 14:57:08, SLUS-00752). */
#define TK_REVISION_US_19981013_UNCENSORED "tk-us-19981013-uncensored"
#define TK_REVISION_DEFAULT                TK_REVISION_US_19981013_UNCENSORED
#define TK_REVISION_ID_MAX                 48u

#define TK_SHA256_BYTES                32u
#define TK_SHA256_HEX_LEN              65u

/* PlayStation 1 main RAM: 2 MiB physical DRAM, mirrored across an 8 MiB bus window. */
#define TK_PS1_RAM_SIZE                0x00200000u
#define TK_PS1_RAM_MIRROR_WINDOW       0x00800000u
#define TK_PS1_EXE_HEADER_SIZE         0x00000800u

/* Verified shared load base for PRACTICE.BIN and K*.BIN overlays in SLUS-00752
 * (GAME.EXE CRT0 BSS end at 0x800665E8/0x80066630 and literal at 0x8006669C;
 * verified against all 12 overlays' internal J/JAL targets & GAME.EXE JALs). */
#define TK_OVERLAY_DEFAULT_LOAD_BASE   0x800EEC90u

#define TK_MAX_IMAGE_SLOTS             64u
#define TK_MAX_TOMBSTONES              128u

/* -------------------------------------------------------------------------
 * Portable FIPS 180-4 SHA-256 helpers (zero external link dependencies)
 * ------------------------------------------------------------------------- */
typedef struct TkSha256Ctx {
    uint32_t state[8];
    uint64_t bit_len;
    uint8_t  buffer[64];
    size_t   buffer_len;
} TkSha256Ctx;

void tk_sha256_init(TkSha256Ctx *ctx);
void tk_sha256_update(TkSha256Ctx *ctx, const uint8_t *data, size_t len);
void tk_sha256_final(TkSha256Ctx *ctx, uint8_t out[TK_SHA256_BYTES]);
void tk_sha256_compute(const uint8_t *data, size_t len, uint8_t out[TK_SHA256_BYTES]);
void tk_sha256_to_hex(const uint8_t digest[TK_SHA256_BYTES], char out_hex[TK_SHA256_HEX_LEN]);
bool tk_sha256_from_hex(const char *hex, uint8_t out_digest[TK_SHA256_BYTES]);
bool tk_sha256_equal(const uint8_t a[TK_SHA256_BYTES], const uint8_t b[TK_SHA256_BYTES]);
bool tk_sha256_is_zero(const uint8_t digest[TK_SHA256_BYTES]);

/* -------------------------------------------------------------------------
 * PS1 MIPS R3000A address normalization (physical RAM mirrors vs guest VAs)
 * ------------------------------------------------------------------------- */
typedef enum TkAddrSegment {
    TK_SEG_KUSEG = 0, /* 0x00000000..0x7FFFFFFF */
    TK_SEG_KSEG0 = 1, /* 0x80000000..0x9FFFFFFF (cached) */
    TK_SEG_KSEG1 = 2, /* 0xA0000000..0xBFFFFFFF (uncached) */
    TK_SEG_OTHER = 3  /* 0xC0000000..0xFFFFFFFF (KSEG2) */
} TkAddrSegment;

TkAddrSegment tk_addr_segment(uint32_t va);

/* Normalizes KUSEG/KSEG0/KSEG1 primary 2 MiB RAM addresses:
 *   0x00000000..0x001FFFFF -> 0x00000000..0x001FFFFF
 *   0x80000000..0x801FFFFF -> 0x00000000..0x001FFFFF
 *   0xA0000000..0xA01FFFFF -> 0x00000000..0x001FFFFF
 * Returns false for non-RAM addresses (IO, scratchpad, BIOS ROM, KSEG2, >2 MiB). */
bool tk_addr_to_phys_ram(uint32_t va, uint32_t *phys_out);

/* Normalizes RAM write/DMA addresses across both primary 2 MiB and the 8 MiB
 * hardware DRAM mirror window (folding mod 2 MiB). Rejects IO/BIOS/KSEG2. */
bool tk_addr_write_to_phys_ram(uint32_t va, uint32_t *phys_out);

/* Canonical KSEG0 representation of a 2 MiB physical RAM offset. */
uint32_t tk_phys_to_kseg0(uint32_t phys);

/* True iff both VAs alias the exact same physical 2 MiB RAM byte. */
bool tk_addr_same_phys_ram(uint32_t va_a, uint32_t va_b);

/* -------------------------------------------------------------------------
 * Known revision catalog (tk-us-19981013-uncensored / SLUS-00752)
 * ------------------------------------------------------------------------- */
typedef enum TkImageKind {
    TK_IMAGE_KIND_UNKNOWN      = 0,
    TK_IMAGE_KIND_RESIDENT_EXE = 1,
    TK_IMAGE_KIND_OVERLAY      = 2
} TkImageKind;

typedef enum TkProgramId {
    TK_IMG_NONE         = 0,
    TK_IMG_BOOT_SLUS    = 1,  /* SLUS_007.52 */
    TK_IMG_MAIN_GAME    = 2,  /* GAME.EXE */
    TK_IMG_OVL_PRACTICE = 3,  /* PSXDATA/PRACTICE.BIN */
    TK_IMG_OVL_KAPE     = 4,  /* PSXDATA/KILLS/APE/KAPE.BIN */
    TK_IMG_OVL_KCAN     = 5,  /* PSXDATA/KILLS/CANIBAL/KCAN.BIN */
    TK_IMG_OVL_KCNT     = 6,  /* PSXDATA/KILLS/CONTORT/KCNT.BIN */
    TK_IMG_OVL_KDMN     = 7,  /* PSXDATA/KILLS/DEMON/KDMN.BIN */
    TK_IMG_OVL_KDOC     = 8,  /* PSXDATA/KILLS/DOCTOR/KDOC.BIN */
    TK_IMG_OVL_KDOM     = 9,  /* PSXDATA/KILLS/DOMINA/KDOM.BIN */
    TK_IMG_OVL_KFIR     = 10, /* PSXDATA/KILLS/FIRE/KFIR.BIN */
    TK_IMG_OVL_KHAF     = 11, /* PSXDATA/KILLS/HAFFHAFF/KHAF.BIN */
    TK_IMG_OVL_KIMP     = 12, /* PSXDATA/KILLS/IMP/KIMP.BIN */
    TK_IMG_OVL_KJES     = 13, /* PSXDATA/KILLS/JESTER/KJES.BIN */
    TK_IMG_OVL_KTOR     = 14, /* PSXDATA/KILLS/TORTURE/KTOR.BIN */
    TK_IMG_COUNT        = 15
} TkProgramId;

typedef struct TkImageCatalogEntry {
    TkProgramId  program_id;
    TkImageKind  kind;
    const char  *disc_path;
    uint32_t     lba;
    uint32_t     file_bytes;
    uint32_t     header_bytes;
    uint32_t     default_load_addr;
    uint32_t     mapped_size;
    uint32_t     entry_pc;
    const char  *expected_sha256_hex;
    const char  *expected_payload_sha256_hex;
} TkImageCatalogEntry;

const TkImageCatalogEntry *tk_image_catalog_get(TkProgramId program_id);
const TkImageCatalogEntry *tk_image_catalog_find_by_path(const char *disc_path);
const TkImageCatalogEntry *tk_image_catalog_find_by_lba(uint32_t lba);
size_t tk_image_catalog_count(void);

/* -------------------------------------------------------------------------
 * Dispatch keys, invalidation reasons, counters, and registry state
 * ------------------------------------------------------------------------- */
typedef enum TkInvalReason {
    TK_INVAL_NONE             = 0,
    TK_INVAL_CPU_WRITE        = 1,
    TK_INVAL_DMA_WRITE        = 2,
    TK_INVAL_CD_LOAD          = 3,
    TK_INVAL_OVERWRITE        = 4,
    TK_INVAL_OVERWRITE_TAIL   = 5,
    TK_INVAL_CPU_RESET        = 6,
    TK_INVAL_SAVESTATE_RELOAD = 7,
    TK_INVAL_DIGEST_MISMATCH  = 8,
    TK_INVAL_MANUAL           = 9
} TkInvalReason;

typedef enum TkRunPhase {
    TK_RUN_PHASE_COLD = 0,
    TK_RUN_PHASE_WARM = 1
} TkRunPhase;

typedef enum TkDispatchStatus {
    TK_DISPATCH_NATIVE   = 0,
    TK_DISPATCH_FALLBACK = 1
} TkDispatchStatus;

typedef enum TkDispatchReason {
    TK_DISPATCH_REASON_OK                    = 0,
    TK_DISPATCH_REASON_BAD_ADDR              = 1,
    TK_DISPATCH_REASON_UNALIGNED_PC          = 2,
    TK_DISPATCH_REASON_NO_OWNER              = 3,
    TK_DISPATCH_REASON_INVALIDATED_WRITE     = 4,
    TK_DISPATCH_REASON_INVALIDATED_TAIL      = 5,
    TK_DISPATCH_REASON_INVALIDATED_RESET     = 6,
    TK_DISPATCH_REASON_INVALIDATED_SAVESTATE = 7,
    TK_DISPATCH_REASON_DIGEST_MISMATCH       = 8,
    TK_DISPATCH_REASON_KEY_MISMATCH          = 9,
    TK_DISPATCH_REASON_UNCOMPILED_PC         = 10
} TkDispatchReason;

/* Every dispatch lookup is keyed on all 6 dimensions:
 * (revision_id, program_id, load_addr, generation, byte_digest_sha256, pc). */
typedef struct TkDispatchKey {
    char        revision_id[TK_REVISION_ID_MAX];
    TkProgramId program_id;
    uint32_t    load_addr;
    uint64_t    generation;
    uint8_t     byte_digest_sha256[TK_SHA256_BYTES];
    uint32_t    pc;
} TkDispatchKey;

typedef int (*TkNativeDispatchFn)(void *cpu_state, uint32_t pc, void *user_data);

typedef struct TkDispatchResult {
    TkDispatchStatus   status;
    TkDispatchReason   reason;
    TkDispatchKey      key;
    TkNativeDispatchFn fn;
    void              *user_data;
    TkInvalReason      last_inval_reason;
} TkDispatchResult;

typedef struct TkExecCounters {
    uint64_t native_hits;
    uint64_t fallback_entries;
    uint64_t fallback_calls;
    uint64_t fallback_cycles;
    uint64_t stale_rejections;
} TkExecCounters;

typedef struct TkImageStats {
    TkProgramId    program_id;
    uint64_t       load_count;
    uint64_t       invalidation_count;
    uint64_t       tail_invalidation_count;
    TkExecCounters counters[2]; /* [TK_RUN_PHASE_COLD], [TK_RUN_PHASE_WARM] */
} TkImageStats;

typedef struct TkPcStats {
    TkProgramId    program_id;
    uint32_t       pc;          /* canonical KSEG0 PC for RAM, raw VA otherwise */
    uint32_t       segment_mask;/* bitmask of (1u << TkAddrSegment) observed */
    TkExecCounters counters[2]; /* [TK_RUN_PHASE_COLD], [TK_RUN_PHASE_WARM] */
} TkPcStats;

typedef struct TkImageSlot {
    bool          occupied;
    bool          active;
    TkProgramId   program_id;
    TkImageKind   kind;
    uint32_t      phys_start;
    uint32_t      size;
    uint32_t      canonical_load_addr;
    uint32_t      entry_pc;
    uint64_t      generation;
    uint8_t       live_digest_sha256[TK_SHA256_BYTES];
    bool          matches_expected_digest;
    TkInvalReason last_inval_reason;
    uint32_t      last_inval_phys;
    uint32_t      last_inval_size;
} TkImageSlot;

typedef struct TkInvalTombstone {
    bool          valid;
    TkProgramId   previous_program_id;
    uint64_t      previous_generation;
    uint32_t      phys_start;
    uint32_t      phys_end;
    TkInvalReason reason;
} TkInvalTombstone;

typedef struct TkNativeBinding {
    TkDispatchKey      key;
    uint32_t           phys_load_addr;
    uint32_t           phys_pc;
    bool               pin_generation;
    TkNativeDispatchFn fn;
    void              *user_data;
} TkNativeBinding;

typedef struct TkImageRegistry {
    char             revision_id[TK_REVISION_ID_MAX];
    uint32_t         overlay_load_base;
    uint64_t         global_generation;
    TkRunPhase       run_phase;

    TkImageSlot      slots[TK_MAX_IMAGE_SLOTS];
    TkInvalTombstone tombstones[TK_MAX_TOMBSTONES];
    size_t           tombstone_cursor;

    TkImageStats     image_stats[TK_IMG_COUNT];
    TkExecCounters   unowned_counters[2];

    TkNativeBinding *bindings;
    size_t           binding_count;
    size_t           binding_cap;

    TkPcStats       *pc_stats;
    size_t           pc_stats_count;
    size_t           pc_stats_cap;
} TkImageRegistry;

/* Lifecycle and configuration */
bool tk_image_registry_init(TkImageRegistry *reg, const char *revision_id);
void tk_image_registry_destroy(TkImageRegistry *reg);

bool     tk_image_registry_set_overlay_base(TkImageRegistry *reg, uint32_t load_addr);
uint32_t tk_image_registry_get_overlay_base(const TkImageRegistry *reg);

void       tk_image_registry_set_run_phase(TkImageRegistry *reg, TkRunPhase phase);

/* Image loading (automatically invalidates overlapping owners and stale tails) */
bool tk_image_registry_load_image(TkImageRegistry *reg,
                                  TkProgramId program_id,
                                  uint32_t load_addr,
                                  const uint8_t *bytes,
                                  uint32_t size,
                                  uint64_t *out_generation);

/* Load a full PS-X EXE image (2048-byte header + payload). Optionally enforces
 * catalog SHA-256 verification on the full executable file before activating. */
bool tk_image_registry_load_psx_exe(TkImageRegistry *reg,
                                    TkProgramId program_id,
                                    const uint8_t *exe_file,
                                    size_t exe_file_size,
                                    bool verify_expected_file_sha256,
                                    uint64_t *out_generation);

/* Invalidation on CPU writes, partial/full DMA, CD loads, resets, and savestate reloads */
size_t tk_image_registry_invalidate_range(TkImageRegistry *reg,
                                          uint32_t addr,
                                          uint32_t size,
                                          TkInvalReason reason);
size_t tk_image_registry_on_cpu_reset(TkImageRegistry *reg);
size_t tk_image_registry_on_savestate_reload(TkImageRegistry *reg);

/* Ownership queries */
bool tk_image_registry_find_active_at(const TkImageRegistry *reg,
                                      uint32_t va,
                                      TkImageSlot *out_slot);
bool tk_image_registry_get_active_program(const TkImageRegistry *reg,
                                          TkProgramId program_id,
                                          TkImageSlot *out_slot);
bool tk_image_registry_find_tombstone_at(const TkImageRegistry *reg,
                                         uint32_t va,
                                         TkInvalTombstone *out_tombstone);

/* Native target binding and keyed dispatch */
bool tk_image_registry_register_native(TkImageRegistry *reg,
                                       const TkDispatchKey *key,
                                       TkNativeDispatchFn fn,
                                       void *user_data,
                                       bool pin_generation);

bool tk_image_registry_build_dispatch_key(const TkImageRegistry *reg,
                                          uint32_t pc,
                                          const uint8_t *live_ram,
                                          size_t ram_size,
                                          TkDispatchKey *out_key,
                                          TkDispatchReason *out_reason);

bool tk_image_registry_validate_key(const TkImageRegistry *reg,
                                    const TkDispatchKey *key,
                                    const uint8_t *live_ram,
                                    size_t ram_size,
                                    TkDispatchReason *out_reason);

TkDispatchStatus tk_image_registry_dispatch(TkImageRegistry *reg,
                                            uint32_t pc,
                                            const uint8_t *live_ram,
                                            size_t ram_size,
                                            TkDispatchResult *out_result);

TkDispatchStatus tk_image_registry_dispatch_keyed(TkImageRegistry *reg,
                                                  const TkDispatchKey *key,
                                                  const uint8_t *live_ram,
                                                  size_t ram_size,
                                                  TkDispatchResult *out_result);

/* Counters & coverage export (JSON / CSV) */
void tk_image_registry_record_fallback(TkImageRegistry *reg,
                                       TkProgramId program_id,
                                       uint32_t pc,
                                       uint64_t entries,
                                       uint64_t calls,
                                       uint64_t cycles);

bool   tk_image_registry_get_image_stats(const TkImageRegistry *reg,
                                         TkProgramId program_id,
                                         TkImageStats *out_stats);
bool   tk_image_registry_get_pc_stats(const TkImageRegistry *reg,
                                      TkProgramId program_id,
                                      uint32_t pc,
                                      TkPcStats *out_stats);

bool tk_image_registry_export_coverage_json(const TkImageRegistry *reg,
                                            char *buf,
                                            size_t buf_cap,
                                            size_t *out_len);
bool tk_image_registry_export_coverage_csv(const TkImageRegistry *reg,
                                           char *buf,
                                           size_t buf_cap,
                                           size_t *out_len);
bool tk_image_registry_write_coverage_json(const TkImageRegistry *reg, const char *path);
bool tk_image_registry_write_coverage_csv(const TkImageRegistry *reg, const char *path);

const char *tk_image_kind_name(TkImageKind kind);

#ifdef __cplusplus
}
#endif

#endif /* TK_IMAGE_REGISTRY_H */
