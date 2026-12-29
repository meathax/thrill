/*
 * tk_impact_events.h — Thrill Kill Remaster M1 / M9.1
 *                      Committed Combat Impact Event Stream & Overlay Ownership
 *
 * Targets the verified October 1998 Full Uncensored disc:
 *   Thrill Kill (U) [SLUS-00752] · 1998-10-13 14:57:08 · tk-us-19981013-uncensored
 *
 * Invariants:
 *   1. One committed event per confirmed hurt or finisher transition — NEVER
 *      from apparent screen overlap, whiffs, blocked strikes, or repeated presents.
 *   2. Deterministic cosmetic_seed derived strictly from
 *      (match_epoch, tick, sequence, attacker_lifetime, victim_lifetime, move_id),
 *      100% independent of guest RNG, host wall clock, or render cadence.
 *   3. Tracks guest BLOOD ON/OFF state (OPTIONS.SPR indices 99 / 101 / 102 +
 *      live combat gate). When BLOOD == OFF, immediately halts new events and
 *      asserts clear_all_remaster_blood = true.
 *   4. Tracks distinct overlay owner generations and SHA-256 digests at shared
 *      address 0x800EEC90 across all 11 kill overlays (KTOR..KFIR) and
 *      PRACTICE.BIN (KAPE max 22,576 bytes -> 0x800F44C0 exclusive).
 *   5. Supports compact checksummed checkpoint serialization and safe reset on
 *      round, rematch, overlay swap, Practice reset, or corrupt restoration.
 *   6. Value-only records with ZERO guest RAM pointers.
 */

#ifndef TK_IMPACT_EVENTS_H
#define TK_IMPACT_EVENTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Verified Oct-1998 Disc Constants (Blood Option Sprites & 0x800EEC90 Overlays)
 * ========================================================================= */

#define TK_IMPACT_REVISION_KEY             "tk-us-19981013-uncensored"
#define TK_IMPACT_SHA256_BYTES             32u
#define TK_IMPACT_MAX_EVENTS               2048u
#define TK_IMPACT_MAX_ACTIVE_HURT_WINDOWS  64u

/* Verified zero-based OPTIONS.SPR sprite indices (remaster.md M9.1). */
#define TK_OPTIONS_SPR_BLOOD_LABEL_IDX     99u
#define TK_OPTIONS_SPR_BLOOD_ON_IDX        101u
#define TK_OPTIONS_SPR_BLOOD_OFF_IDX       102u

/* Verified Oct-1998 GAME.EXE shared overlay region and loader sites. */
#define TK_OCT98_OVERLAY_BASE_VA           0x800EEC90u
#define TK_OCT98_OVERLAY_KAPE_MAX_BYTES    22576u      /* 0x5830 */
#define TK_OCT98_OVERLAY_END_MAX_VA        0x800F44C0u /* 0x800EEC90 + 22576 exclusive */
#define TK_OCT98_OVERLAY_LITERAL_VA        0x8006669Cu
#define TK_OCT98_KILL_LOADER_FN            0x80016650u
#define TK_OCT98_KILL_COPY_SITE            0x8001675Cu
#define TK_OCT98_OVERLAY_DISPATCHER_FN     0x80025E58u
#define TK_OCT98_PRACTICE_LOADER_FN        0x8001BD34u
#define TK_OCT98_PRACTICE_COPY_SITE        0x8001BDA4u
#define TK_OCT98_KILL_LOADER_STATE_VA      0x8009FA00u
#define TK_OCT98_KILLER_SLOT_VA            0x8009F634u
#define TK_OCT98_VICTIM_SLOT_VA            0x8009F640u
#define TK_OCT98_GAME_MODE_VA              0x800BE6F8u
#define TK_OCT98_KDOM_CALLSITE_VA          0x8005939Cu
#define TK_OCT98_KDOM_ENTRY_VA             0x800EED84u
#define TK_OCT98_PRACTICE_INIT_VA          0x800EF634u

/* Verified 12-overlay inventory sharing 0x800EEC90. */
typedef enum TkOverlayKind {
    TK_OVL_NONE     = 0,
    TK_OVL_PRACTICE = 1,  /* PSXDATA/PRACTICE.BIN (13,800 B) */
    TK_OVL_KTOR     = 2,  /* PSXDATA/KILLS/TORTURE/KTOR.BIN (18,136 B) */
    TK_OVL_KJES     = 3,  /* PSXDATA/KILLS/JESTER/KJES.BIN (11,952 B) */
    TK_OVL_KDOC     = 4,  /* PSXDATA/KILLS/DOCTOR/KDOC.BIN (17,452 B) */
    TK_OVL_KDOM     = 5,  /* PSXDATA/KILLS/DOMINA/KDOM.BIN (14,520 B) */
    TK_OVL_KDMN     = 6,  /* PSXDATA/KILLS/DEMON/KDMN.BIN (11,948 B) */
    TK_OVL_KIMP     = 7,  /* PSXDATA/KILLS/IMP/KIMP.BIN (8,844 B) */
    TK_OVL_KCAN     = 8,  /* PSXDATA/KILLS/CANIBAL/KCAN.BIN (9,780 B) */
    TK_OVL_KHAF     = 9,  /* PSXDATA/KILLS/HAFFHAFF/KHAF.BIN (16,752 B) */
    TK_OVL_KCNT     = 10, /* PSXDATA/KILLS/CONTORT/KCNT.BIN (6,860 B) */
    TK_OVL_KAPE     = 11, /* PSXDATA/KILLS/APE/KAPE.BIN (22,576 B) */
    TK_OVL_KFIR     = 12, /* PSXDATA/KILLS/FIRE/KFIR.BIN (18,160 B) */
    TK_OVL_UNKNOWN  = 13,
    TK_OVL_COUNT    = 14
} TkOverlayKind;

typedef struct TkOverlaySpec {
    TkOverlayKind kind;
    const char   *name;
    const char   *disc_path;
    uint32_t      load_va;
    uint32_t      byte_size;
    uint32_t      end_va_exclusive;
    const char   *expected_sha256_hex;
} TkOverlaySpec;

/* Active overlay ownership snapshot at 0x800EEC90. */
typedef struct TkOverlayOwnership {
    TkOverlayKind kind;
    uint64_t      overlay_gen;
    uint32_t      load_va;
    uint32_t      byte_size;
    uint32_t      end_va_exclusive;
    uint32_t      stale_tail_start_va;
    uint32_t      stale_tail_bytes;
    uint8_t       overlay_hash[TK_IMPACT_SHA256_BYTES];
    bool          digest_verified;
    bool          active;
} TkOverlayOwnership;

/* =========================================================================
 * Guest BLOOD ON/OFF Option & Combat Gate State
 * ========================================================================= */

typedef enum TkBloodSetting {
    TK_BLOOD_UNPROVEN = 0, /* Option/combat gate not yet verified; keep native effects */
    TK_BLOOD_ON       = 1, /* Verified enabled in OPTIONS / combat gate */
    TK_BLOOD_OFF      = 2  /* Verified disabled; halt events & clear all remaster blood */
} TkBloodSetting;

typedef enum TkBloodGateSource {
    TK_BLOOD_SRC_NONE          = 0,
    TK_BLOOD_SRC_OPTIONS_SPR   = 1, /* Observed OPTIONS.SPR index 101 (ON) / 102 (OFF) */
    TK_BLOOD_SRC_CARD_LOAD     = 2, /* Cold reload from memory card save */
    TK_BLOOD_SRC_COMBAT_GATE   = 3, /* Live combat blood flag / packet gate */
    TK_BLOOD_SRC_EXPLICIT_TEST = 4
} TkBloodGateSource;

typedef struct TkBloodGateState {
    TkBloodSetting    setting;
    TkBloodGateSource source;
    uint32_t          last_options_sprite_idx; /* 99/101/102 when observed */
    bool              combat_gate_confirmed;
    bool              clear_all_remaster_blood; /* True whenever BLOOD=OFF */
    bool              allow_suppress_stock_blood;
    uint64_t          toggle_count;
} TkBloodGateState;

/* =========================================================================
 * Combat Impact Event Contract (Value-Only, Zero Guest RAM Pointers)
 * ========================================================================= */

typedef enum TkImpactPhase {
    TK_IMPACT_PHASE_NONE               = 0,
    TK_IMPACT_PHASE_HURT_TRANSITION    = 1,
    TK_IMPACT_PHASE_MULTI_HIT_STEP     = 2,
    TK_IMPACT_PHASE_THROW_SLAM         = 3,
    TK_IMPACT_PHASE_FINISHER_BEAT      = 4,
    TK_IMPACT_PHASE_FINISHER_DISMEMBER = 5
} TkImpactPhase;

typedef enum TkCombatContactKind {
    TK_CONTACT_UNKNOWN             = 0,
    TK_CONTACT_WHIFF               = 1, /* Attack did not connect */
    TK_CONTACT_BLOCKED             = 2, /* Struck a guard/block state */
    TK_CONTACT_SCREEN_OVERLAP_ONLY = 3, /* Visual overlap without hurt transition */
    TK_CONTACT_CONFIRMED_HURT      = 4, /* Verified hurt-state transition */
    TK_CONTACT_CONFIRMED_THROW     = 5, /* Verified throw/slam impact */
    TK_CONTACT_CONFIRMED_FINISHER  = 6  /* Verified finisher beat callback */
} TkCombatContactKind;

enum TkImpactFlags {
    TK_IMPACT_FLAG_NONE                   = 0u,
    TK_IMPACT_FLAG_FINISHER               = 1u << 0,
    TK_IMPACT_FLAG_STOCK_BLOOD_CONFIRMED  = 1u << 1,
    TK_IMPACT_FLAG_LIMB_HIDDEN_TRANSITION = 1u << 2,
    TK_IMPACT_FLAG_MULTI_HIT              = 1u << 3
};

typedef enum TkImpactSubmitStatus {
    TK_IMPACT_COMMITTED                 = 0,
    TK_IMPACT_REJECT_INVALID_ARGS       = 1,
    TK_IMPACT_REJECT_BLOOD_OFF          = 2,
    TK_IMPACT_REJECT_BLOOD_UNPROVEN     = 3,
    TK_IMPACT_REJECT_WHIFF              = 4,
    TK_IMPACT_REJECT_BLOCKED            = 5,
    TK_IMPACT_REJECT_UNCONFIRMED_OVERLAP = 6,
    TK_IMPACT_REJECT_DUPLICATE          = 7,
    TK_IMPACT_REJECT_REPEATED_PRESENT   = 8,
    TK_IMPACT_REJECT_INVALID_GEOMETRY   = 9,
    TK_IMPACT_REJECT_LEDGER_FULL        = 10,
    TK_IMPACT_REJECT_OVERLAY_MISMATCH   = 11
} TkImpactSubmitStatus;

/* Committed combat impact event stored in both the ledger and TkCaptureFrame. */
typedef struct TkImpactEvent {
    uint64_t      match_epoch;
    uint64_t      tick;
    uint32_t      sequence;
    uint64_t      attacker_lifetime;
    uint64_t      victim_lifetime;
    int32_t       attacker_slot;
    int32_t       victim_slot;
    uint32_t      move_id;
    uint32_t      move_hit_index;
    TkImpactPhase confirmed_phase;
    uint32_t      surface_part;
    uint32_t      triangle;
    float         barycentrics[3];
    float         position[3];
    float         normal[3];
    float         relative_velocity[3];
    float         severity;
    uint64_t      cosmetic_seed;
    uint8_t       overlay_hash[TK_IMPACT_SHA256_BYTES];
    uint64_t      overlay_gen;
    TkOverlayKind overlay_kind;
    uint32_t      flags;
} TkImpactEvent;

/* Candidate combat contact observation submitted by live hooks or tests. */
typedef struct TkImpactCandidate {
    uint64_t            tick;
    uint64_t            present_serial;
    uint64_t            attacker_lifetime;
    uint64_t            victim_lifetime;
    int32_t             attacker_slot;
    int32_t             victim_slot;
    uint32_t            move_id;
    uint32_t            move_hit_index;      /* 0 for single hit; 0,1,2... for multi-hit */
    uint32_t            hurt_state_generation; /* Monotonic per-victim hurt-entry counter */
    TkCombatContactKind contact_kind;
    TkImpactPhase       phase;
    bool                hurt_state_entered;
    bool                stock_blood_seen;
    bool                limb_hidden_changed;
    int32_t             victim_hp_before;
    int32_t             victim_hp_after;
    uint32_t            surface_part;
    uint32_t            triangle;
    float               barycentrics[3];
    float               position[3];
    float               normal[3];
    float               relative_velocity[3];
    float               severity;
    /* Optional overlay requirement: if non-zero, must match current overlay_gen. */
    uint64_t            expected_overlay_gen;
} TkImpactCandidate;

typedef struct TkImpactLedgerStats {
    uint64_t total_submitted;
    uint64_t total_committed;
    uint64_t rejected_blood_off;
    uint64_t rejected_blood_unproven;
    uint64_t rejected_whiff;
    uint64_t rejected_blocked;
    uint64_t rejected_unconfirmed_overlap;
    uint64_t rejected_duplicate;
    uint64_t rejected_repeated_present;
    uint64_t rejected_invalid_geometry;
    uint64_t rejected_ledger_full;
    uint64_t rejected_overlay_mismatch;
    uint64_t overlay_swaps;
    uint64_t overlay_attachment_invalidations;
    uint64_t round_resets;
    uint64_t rematch_resets;
    uint64_t practice_resets;
    uint64_t camera_cuts_preserved_stains;
    uint64_t blood_off_clears;
    uint64_t checkpoint_restores;
    uint64_t checkpoint_corrupt_resets;
} TkImpactLedgerStats;

typedef struct TkImpactLedger TkImpactLedger;

/* =========================================================================
 * Pure Helpers: Overlay Catalog, SHA-256 & Deterministic Seed Derivation
 * ========================================================================= */

const TkOverlaySpec *tk_overlay_spec_get(TkOverlayKind kind);
const TkOverlaySpec *tk_overlay_spec_find_by_sha256(const uint8_t digest[TK_IMPACT_SHA256_BYTES]);
const char          *tk_overlay_kind_name(TkOverlayKind kind);
const char          *tk_impact_status_name(TkImpactSubmitStatus status);

void tk_impact_sha256(const uint8_t *data, size_t len, uint8_t out_digest[TK_IMPACT_SHA256_BYTES]);

/* Derive cosmetic_seed STRICTLY from the 6-field committed event key.
 * 100% independent of guest RNG, wall clock, pointers, or presentation FPS. */
uint64_t tk_impact_derive_cosmetic_seed(uint64_t match_epoch,
                                        uint64_t tick,
                                        uint32_t sequence,
                                        uint64_t attacker_lifetime,
                                        uint64_t victim_lifetime,
                                        uint32_t move_id);

/* =========================================================================
 * Ledger Lifecycle, Blood Gate, Overlay Ownership & Event Submission
 * ========================================================================= */

TkImpactLedger *tk_impact_ledger_create(uint32_t max_events);
void            tk_impact_ledger_destroy(TkImpactLedger *ledger);

/* Transition boundaries:
 *   - Round / rematch / Practice resets advance match_epoch and clear stains.
 *   - Camera cuts preserve physical stains and committed events. */
void tk_impact_ledger_on_round_reset(TkImpactLedger *ledger);
void tk_impact_ledger_on_rematch(TkImpactLedger *ledger);
void tk_impact_ledger_on_camera_cut(TkImpactLedger *ledger);

/* Track guest BLOOD ON/OFF state from OPTIONS.SPR (99/101/102) or combat gate.
 * Transitioning to TK_BLOOD_OFF immediately sets clear_all_remaster_blood=true
 * and clears committed remaster blood events so no stale blood remains. */
void tk_impact_ledger_observe_options_sprite(TkImpactLedger *ledger, uint32_t sprite_index);
void tk_impact_ledger_set_blood_gate(TkImpactLedger *ledger,
                                     TkBloodSetting setting,
                                     TkBloodGateSource source,
                                     bool combat_gate_confirmed);
void tk_impact_ledger_get_blood_gate(const TkImpactLedger *ledger, TkBloodGateState *out_state);
void tk_impact_ledger_acknowledge_blood_clear(TkImpactLedger *ledger);

/* Track overlay loads at 0x800EEC90 (KDOM / Practice / KAPE / etc.).
 * Computes SHA-256 of loaded bytes, bumps overlay_gen strictly monotonically,
 * records stale tail if shorter than prior overlay, and invalidates prior
 * overlay-owned finisher events while preserving surviving regular actor stains
 * (unless transitioning into/out of Practice with clear_match_on_practice). */
bool tk_impact_ledger_on_overlay_load(TkImpactLedger *ledger,
                                      TkOverlayKind hinted_kind,
                                      uint32_t load_va,
                                      const uint8_t *overlay_bytes,
                                      uint32_t byte_size,
                                      bool clear_match_on_practice,
                                      TkOverlayOwnership *out_ownership);

void tk_impact_ledger_get_overlay(const TkImpactLedger *ledger, TkOverlayOwnership *out_ownership);

/* Submit a combat contact candidate. Commits strictly one TkImpactEvent iff
 * BLOOD == ON (proven), contact is a confirmed hurt/throw/finisher transition,
 * geometry is valid, overlay generation matches (for finisher beats), and the
 * contact is not a duplicate or repeated present. */
TkImpactSubmitStatus tk_impact_ledger_submit(TkImpactLedger *ledger,
                                             const TkImpactCandidate *cand,
                                             TkImpactEvent *out_committed);

/* Notify when a victim exits hurt state so a later hit with the same move_id
 * can cleanly commit as a new impact. */
void tk_impact_ledger_note_victim_recovered(TkImpactLedger *ledger, uint64_t victim_lifetime);

/* Retire the oldest committed events so that at most `keep` remain. Dedup
 * windows, epoch and per-tick sequence are kept, so a long round never runs out
 * of ledger space and never repeats an ID. Returns the number retired. */
uint32_t tk_impact_ledger_compact(TkImpactLedger *ledger, uint32_t keep);

/* A valid restore moved the round back to `tick`: forget what happened later so
 * the replayed contacts commit again with the same IDs. */
void tk_impact_ledger_rewind(TkImpactLedger *ledger, uint64_t tick);

/* Query committed events and telemetry. */
uint64_t             tk_impact_ledger_match_epoch(const TkImpactLedger *ledger);
uint32_t             tk_impact_ledger_event_count(const TkImpactLedger *ledger);
const TkImpactEvent *tk_impact_ledger_events(const TkImpactLedger *ledger, uint32_t *out_count);
uint32_t             tk_impact_ledger_active_overlay_event_count(const TkImpactLedger *ledger,
                                                                 uint64_t overlay_gen);
void                 tk_impact_ledger_get_stats(const TkImpactLedger *ledger,
                                                TkImpactLedgerStats *out_stats);

/* Compact binary checkpoint serialization & validated restoration.
 * On any format/magic/version/bounds/checksum error, deserialize safely resets
 * the ledger, increments checkpoint_corrupt_resets, and returns false. */
size_t tk_impact_ledger_checkpoint_size(const TkImpactLedger *ledger);
bool   tk_impact_ledger_serialize(const TkImpactLedger *ledger,
                                  uint8_t *out_buf,
                                  size_t capacity,
                                  size_t *out_written);
bool   tk_impact_ledger_deserialize(TkImpactLedger *ledger,
                                    const uint8_t *buf,
                                    size_t len);

#ifdef __cplusplus
}
#endif

#endif /* TK_IMPACT_EVENTS_H */
