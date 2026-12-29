#include "tk_runtime_hooks.h"
#include "tk_pc_save.h"
#include "tk_match_profile.h"
#include "tk_timeline.h"

#include "cpu_state.h"
#include "debug_server.h"
#include "dirty_ram_interp.h"
#include "execution_counts.h"
#include "func_override.h"
#include "memcard.h"
#include "mod_plugins.h"
#include "overlay_loader.h"
#include "psx_memory.h"
#include "psx_netplay.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

/* =========================================================================
 * Thread Synchronization (guards g_rt, registry, rings, and mc_slots)
 * ========================================================================= */

#ifdef _WIN32
static INIT_ONCE g_rt_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_rt_lock;

static BOOL CALLBACK rt_lock_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    InitializeCriticalSection(&g_rt_lock);
    return TRUE;
}

static void rt_lock(void) {
    InitOnceExecuteOnce(&g_rt_lock_once, rt_lock_init_cb, NULL, NULL);
    EnterCriticalSection(&g_rt_lock);
}

static void rt_unlock(void) {
    LeaveCriticalSection(&g_rt_lock);
}

static FILE *rt_fopen_utf8(const char *path, const wchar_t *mode) {
    if (!path || !path[0]) {
        return NULL;
    }
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (n <= 0) {
        return NULL;
    }
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, n) <= 0) {
        free(w);
        return NULL;
    }
    FILE *f = _wfopen(w, mode);
    free(w);
    return f;
}
#else
static pthread_once_t g_rt_lock_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_rt_lock;

static void rt_lock_init_cb(void) {
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_rt_lock, &attr);
    pthread_mutexattr_destroy(&attr);
}

static void rt_lock(void) {
    pthread_once(&g_rt_lock_once, rt_lock_init_cb);
    pthread_mutex_lock(&g_rt_lock);
}

static void rt_unlock(void) {
    pthread_mutex_unlock(&g_rt_lock);
}
#endif

/* =========================================================================
 * Verified guest instruction guard words for Thrill Kill
 * (USA Full Uncensored 1998-10-13 / tk-us-19981013-uncensored / SLUS-00752)
 * Cross-checked directly against SLUS_007.52 and GAME.EXE payloads.
 * ========================================================================= */

/* SLUS_007.52 entry (0x801B1F34) */
static const uint32_t k_guard_slus_entry[4] = {
    0x3C02801Eu, 0x24426EF8u, 0x3C038020u, 0x2463AC70u
};

/* GAME.EXE entry (0x800665E0) */
static const uint32_t k_guard_game_entry[4] = {
    0x3C02800Au, 0x2442F3C0u, 0x3C03800Fu, 0x2463EC90u
};

/* BIOS Exec(A0:0x43) trampoline present at both SLUS 0x801B2000 and GAME 0x800799C8 */
static const uint32_t k_guard_exec_stub[4] = {
    0x240A00A0u, 0x01400008u, 0x24090043u, 0x00000000u
};

/* GAME.EXE byte-copy memcpy (0x80079BF8) used by PRACTICE.BIN & K*.BIN loaders */
static const uint32_t k_guard_game_memcpy[4] = {
    0x1080000Au, 0x00001021u, 0x18C00007u, 0x00801821u
};

/* Guarded instruction-hook words for manifest-enabled instruction tracing */
static const uint32_t k_insn_slus_exec_jal     = 0x0C06C800u; /* 0x801AD89C: jal 0x801B2000 */
static const uint32_t k_insn_game_ret_lw       = 0x8F85011Cu; /* 0x8001F0E0: lw a1, 0x11c(gp) */
static const uint32_t k_insn_game_exec_jal     = 0x0C01E672u; /* 0x8001F14C: jal 0x800799C8 */
static const uint32_t k_insn_practice_ovl_lui  = 0x3C048006u; /* 0x8001BD98: lui a0, 0x8006 */
static const uint32_t k_insn_kill_ovl_lui      = 0x3C048006u; /* 0x80016748: lui a0, 0x8006 */

/* =========================================================================
 * Plugin runtime state (host-only observability & invalidation coordinator)
 * ========================================================================= */

typedef struct TkRuntimeHooksState {
    bool                      initialized;
    bool                      overrides_installed;
    bool                      atexit_registered;

    TkImageRegistry           registry;

    TkProgramId               active_resident;
    uint64_t                  active_resident_gen;

    TkProgramId               active_overlay;
    uint32_t                  active_overlay_id_word;
    uint32_t                  active_overlay_size;
    uint64_t                  active_overlay_gen;
    uint8_t                   active_overlay_sha256[TK_SHA256_BYTES];
    bool                      active_overlay_digest_ok;

    /* Pending instruction-hook hints before Exec / memcpy fires */
    uint32_t                  pending_exec_callsite;
    TkOverlayLoaderSource     pending_ovl_source;

    uint64_t                  vblank_count;
    uint64_t                  exec_transitions;
    uint64_t                  slus_to_game_count;
    uint64_t                  game_to_slus_count;
    uint64_t                  overlay_loads;
    uint64_t                  overlay_stale_tail_invalidations;
    uint64_t                  overlay_unknown_writes;
    uint64_t                  savestate_reloads;

    TkExecTransitionEvent     exec_ring[TK_RUNTIME_EVENT_LOG_CAP];
    uint64_t                  exec_ring_seq;

    TkOverlayLoadEvent        ovl_ring[TK_RUNTIME_EVENT_LOG_CAP];
    uint64_t                  ovl_ring_seq;

    /* Safe memory card state */
    TkMemcardSlot             mc_slots[TK_MC_SLOT_COUNT];
    TkRuntimeMemcardHookStats mc_stats;

    /* Optional shutdown coverage report path */
    char                      shutdown_export_path[TK_MC_PATH_MAX];

    /* Reusable scratch buffer for overlay hashing (avoids 23 KiB stack frames) */
    uint8_t                   ovl_scratch[TK_OVERLAY_SLOT_MAX_BYTES];
} TkRuntimeHooksState;

static TkRuntimeHooksState g_rt;

/* =========================================================================
 * Helper utilities
 * ========================================================================= */

static void tk_read_guest_ram_bytes(uint32_t va, uint8_t *dst, uint32_t len) {
    for (uint32_t i = 0u; i < len; ++i) {
        dst[i] = psx_host_read_byte(va + i);
    }
}

static uint32_t tk_read_le32(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static bool tk_ranges_overlap_u32(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1) {
    return a0 < b1 && b0 < a1;
}

static void tk_atexit_export(void) {
    tk_pc_save_set_ui_callbacks(NULL);     /* the menu is already gone */
    tk_pc_save_on_clean_shutdown();
    char export_path[TK_MC_PATH_MAX];
    export_path[0] = '\0';
    rt_lock();
    if (g_rt.initialized && g_rt.shutdown_export_path[0] != '\0') {
        memcpy(export_path, g_rt.shutdown_export_path, sizeof(export_path));
    }
    rt_unlock();
    if (export_path[0] != '\0') {
        (void)tk_runtime_hooks_write_coverage_report(export_path);
    }
}

static bool tk_menu_program_active(void) {
    return g_rt.active_resident != TK_IMG_MAIN_GAME && !tk_match_active();      /* a match stands on the host's progress and the room's options */
}

bool tk_runtime_hooks_fight_program_active(void) {
    return g_rt.active_resident == TK_IMG_MAIN_GAME;
}

static void tk_runtime_bind_pc_save_guest_io(void) {
#if defined(THRILL_KILL_TESTING)
    static const TkPcSaveGuestIo k_test_guest_io = {
        psx_host_read_byte,
        psx_host_read_half,
        psx_host_read_word,
        NULL,
        NULL,
        NULL,
        tk_menu_program_active
    };
    tk_pc_save_set_guest_io(&k_test_guest_io);
#else
    static const TkPcSaveGuestIo k_runtime_guest_io = {
        psx_host_read_byte,
        psx_host_read_half,
        psx_host_read_word,
        psx_host_write_byte,
        psx_host_write_half,
        psx_host_write_word,
        tk_menu_program_active
    };
    tk_pc_save_set_guest_io(&k_runtime_guest_io);
#endif
}

/* =========================================================================
 * 4-byte overlay discriminator mapping (0x04..0x0F)
 * ========================================================================= */

TkProgramId tk_runtime_hooks_program_from_overlay_id(uint32_t overlay_id_word) {
    switch (overlay_id_word) {
        case TK_OVL_ID_KTOR:     return TK_IMG_OVL_KTOR;
        case TK_OVL_ID_KJES:     return TK_IMG_OVL_KJES;
        case TK_OVL_ID_KDOM:     return TK_IMG_OVL_KDOM;
        case TK_OVL_ID_KDOC:     return TK_IMG_OVL_KDOC;
        case TK_OVL_ID_KAPE:     return TK_IMG_OVL_KAPE;
        case TK_OVL_ID_KIMP:     return TK_IMG_OVL_KIMP;
        case TK_OVL_ID_KCNT:     return TK_IMG_OVL_KCNT;
        case TK_OVL_ID_KCAN:     return TK_IMG_OVL_KCAN;
        case TK_OVL_ID_KDMN:     return TK_IMG_OVL_KDMN;
        case TK_OVL_ID_KHAF:     return TK_IMG_OVL_KHAF;
        case TK_OVL_ID_KFIR:     return TK_IMG_OVL_KFIR;
        case TK_OVL_ID_PRACTICE: return TK_IMG_OVL_PRACTICE;
        default:                 return TK_IMG_NONE;
    }
}

/* =========================================================================
 * Core Exec transition handler (SLUS_007.52 <-> GAME.EXE)
 * ========================================================================= */

/* The marks are part of the machine, and in a match every PC must set the same ones at the
 * same tick. What this file remembers of the slot is not rewound with the machine: so there
 * the whole slot is marked by the copy itself, and never by the watch that looks for one. */
static bool s_watching;
static TkProgramId s_slot_holds;     /* what the registry has as the resident program, wherever a match went back to */

static void tk_mark_code(uint32_t phys, uint32_t size) {
    if (tk_match_active()) {
        if (s_watching) return;
        if (phys < TK_OVERLAY_SLOT_END_PHYS && phys + size > TK_OVERLAY_SLOT_PHYS) {
            uint32_t end = phys + size;
            if (end < TK_OVERLAY_SLOT_END_PHYS) end = TK_OVERLAY_SLOT_END_PHYS;
            if (phys > TK_OVERLAY_SLOT_PHYS) phys = TK_OVERLAY_SLOT_PHYS;
            size = end - phys;
        }
    }
    dirty_ram_mark_executable_range(phys, size);
}

static void tk_clear_active_overlay_state(uint32_t inval_span, TkInvalReason reason) {
    const uint32_t span = (inval_span > 0u) ? inval_span : TK_OVERLAY_SLOT_MAX_BYTES;
    if (g_rt.active_overlay != TK_IMG_NONE || g_rt.active_overlay_size > 0u || tk_match_active()) {
        (void)tk_image_registry_invalidate_range(&g_rt.registry,
                                                 TK_OVERLAY_SLOT_VA,
                                                 span,
                                                 reason);
        tk_mark_code(TK_OVERLAY_SLOT_PHYS, span);
        overlay_loader_note_code_write();
        overlay_loader_clear_lazy_miss();
    }
    g_rt.active_overlay = TK_IMG_NONE;
    g_rt.active_overlay_id_word = 0u;
    g_rt.active_overlay_size = 0u;
    g_rt.active_overlay_gen = 0u;
    memset(g_rt.active_overlay_sha256, 0, sizeof(g_rt.active_overlay_sha256));
    g_rt.active_overlay_digest_ok = false;
}

bool tk_runtime_hooks_on_exec_transition(TkProgramId to_program,
                                         uint32_t callsite_pc,
                                         uint32_t target_entry_pc,
                                         uint32_t load_addr,
                                         uint32_t payload_size,
                                         const uint8_t *opt_payload_bytes) {
    rt_lock();
    if (!g_rt.initialized) {
        (void)tk_runtime_hooks_init();
    }

    const TkImageCatalogEntry *cat = tk_image_catalog_get(to_program);
    if (!cat || cat->kind != TK_IMAGE_KIND_RESIDENT_EXE) {
        rt_unlock();
        return false;
    }

    const uint32_t eff_load = (load_addr != 0u) ? load_addr : cat->default_load_addr;
    const uint32_t eff_size = (payload_size != 0u) ? payload_size : cat->mapped_size;
    const uint32_t eff_entry = (target_entry_pc != 0u) ? target_entry_pc : cat->entry_pc;

    uint32_t phys_load = 0u;
    if (!tk_addr_to_phys_ram(eff_load, &phys_load) ||
        eff_size == 0u ||
        (uint64_t)phys_load + (uint64_t)eff_size > (uint64_t)TK_PS1_RAM_SIZE) {
        rt_unlock();
        return false;
    }

    /* Acquire live payload bytes BEFORE invalidating outgoing state so an OOM
     * failure leaves prior resident state intact. */
    uint8_t *scratch = NULL;
    const uint8_t *payload = opt_payload_bytes;
    if (!payload) {
        scratch = (uint8_t *)malloc(eff_size);
        if (!scratch) {
            rt_unlock();
            return false;
        }
        tk_read_guest_ram_bytes(eff_load, scratch, eff_size);
        payload = scratch;
    }

    const TkProgramId prev_prog = g_rt.active_resident;

    /* Switching resident executables always invalidates any previous overlay slot
     * AND invalidates the outgoing non-overlapping resident EXE. */
    tk_clear_active_overlay_state(TK_OVERLAY_SLOT_MAX_BYTES, TK_INVAL_CD_LOAD);
    if (tk_match_active()) {
        /* The one that goes, whatever this PC remembers of it. */
        const TkImageCatalogEntry *other = tk_image_catalog_get(
            to_program == TK_IMG_BOOT_SLUS ? TK_IMG_MAIN_GAME : TK_IMG_BOOT_SLUS);
        uint32_t phys = 0u;
        if (other && tk_addr_to_phys_ram(other->default_load_addr, &phys))
            tk_mark_code(phys, other->mapped_size);
    }
    if (prev_prog != TK_IMG_NONE && prev_prog != to_program) {
        TkImageSlot prev_slot;
        if (tk_image_registry_get_active_program(&g_rt.registry, prev_prog, &prev_slot)) {
            (void)tk_image_registry_invalidate_range(&g_rt.registry,
                                                     prev_slot.canonical_load_addr,
                                                     prev_slot.size,
                                                     TK_INVAL_CD_LOAD);
            if (!tk_match_active()) tk_mark_code(prev_slot.phys_start, prev_slot.size);
        }
    }

    uint64_t new_gen = 0u;
    bool loaded = tk_image_registry_load_image(&g_rt.registry,
                                               to_program,
                                               eff_load,
                                               payload,
                                               eff_size,
                                               &new_gen);
    free(scratch);
    if (!loaded) {
        rt_unlock();
        return false;
    }

    /* Set watch range BEFORE marking dirty so overlay_page_gen[] bumps on first load. */
    overlay_watch_set_range(phys_load, eff_size);
    tk_mark_code(phys_load, eff_size);
    overlay_loader_note_code_write();
    overlay_loader_clear_lazy_miss();

    g_rt.active_resident = to_program;
    s_slot_holds = to_program;
    g_rt.active_resident_gen = new_gen;
    g_rt.exec_transitions++;
    if (prev_prog == TK_IMG_BOOT_SLUS && to_program == TK_IMG_MAIN_GAME) {
        g_rt.slus_to_game_count++;
    } else if (prev_prog == TK_IMG_MAIN_GAME && to_program == TK_IMG_BOOT_SLUS) {
        g_rt.game_to_slus_count++;
    }
    const bool notify_slus = (to_program == TK_IMG_BOOT_SLUS);
    const bool ret_from_game = (prev_prog == TK_IMG_MAIN_GAME);
    g_rt.pending_exec_callsite = 0u;

    TkImageSlot slot;
    bool digest_ok = false;
    if (tk_image_registry_get_active_program(&g_rt.registry, to_program, &slot)) {
        digest_ok = slot.matches_expected_digest;
    }

    TkExecTransitionEvent *ev = &g_rt.exec_ring[g_rt.exec_ring_seq % TK_RUNTIME_EVENT_LOG_CAP];
    ev->seq = ++g_rt.exec_ring_seq;
    ev->vblank = (uint32_t)g_rt.vblank_count;
    ev->from_program = prev_prog;
    ev->to_program = to_program;
    ev->callsite_pc = callsite_pc;
    ev->target_entry_pc = eff_entry;
    ev->load_addr = eff_load;
    ev->payload_size = eff_size;
    ev->new_generation = new_gen;
    ev->digest_matched = digest_ok;
    rt_unlock();

    if (notify_slus) {
        tk_pc_save_on_slus_entered(ret_from_game);
    }
    psx_mod_counter_add("tk_runtime.exec_transition", 1u);
    return true;
}

/* =========================================================================
 * Core Overlay Copy & Invalidation Handler ([0x800EEC90, 0x800F4650))
 * ========================================================================= */

bool tk_runtime_hooks_on_overlay_copy(uint32_t dst_va,
                                      uint32_t copied_bytes,
                                      uint32_t caller_ra,
                                      TkOverlayLoaderSource source,
                                      const uint8_t *opt_copied_bytes) {
    rt_lock();
    if (!g_rt.initialized) {
        (void)tk_runtime_hooks_init();
    }
    if (copied_bytes == 0u) {
        rt_unlock();
        return false;
    }

    uint32_t dst_phys = 0u;
    if (!tk_addr_write_to_phys_ram(dst_va, &dst_phys)) {
        rt_unlock();
        return false;
    }

    const uint64_t copy_end64 = (uint64_t)dst_phys + (uint64_t)copied_bytes;
    const uint32_t copy_end = (copy_end64 > (uint64_t)TK_PS1_RAM_SIZE)
        ? TK_PS1_RAM_SIZE
        : (uint32_t)copy_end64;

    if (!tk_ranges_overlap_u32(dst_phys, copy_end,
                               TK_OVERLAY_SLOT_PHYS, TK_OVERLAY_SLOT_END_PHYS)) {
        rt_unlock();
        return false;
    }

    TkOverlayLoaderSource eff_source = source;
    if (eff_source == TK_OVL_SOURCE_UNKNOWN) {
        if ((caller_ra & 0x1FFFFFFFu) == (TK_OVL_PRACTICE_MEMCPY_RA & 0x1FFFFFFFu)) {
            eff_source = TK_OVL_SOURCE_PRACTICE_SITE;
        } else if ((caller_ra & 0x1FFFFFFFu) == (TK_OVL_KILL_MEMCPY_RA & 0x1FFFFFFFu)) {
            eff_source = TK_OVL_SOURCE_KILL_SITE;
        } else if (g_rt.pending_ovl_source != TK_OVL_SOURCE_UNKNOWN) {
            eff_source = g_rt.pending_ovl_source;
        }
    }
    g_rt.pending_ovl_source = TK_OVL_SOURCE_UNKNOWN;

    const TkProgramId prev_ovl = g_rt.active_overlay;
    const uint32_t prev_size = g_rt.active_overlay_size;

    if (dst_phys != TK_OVERLAY_SLOT_PHYS || copied_bytes < 4u ||
        copied_bytes > TK_OVERLAY_SLOT_MAX_BYTES) {
        const uint32_t inval_lo = (dst_phys < TK_OVERLAY_SLOT_PHYS)
            ? dst_phys
            : TK_OVERLAY_SLOT_PHYS;
        const uint32_t prev_end = TK_OVERLAY_SLOT_PHYS + prev_size;
        const uint32_t inval_hi = (copy_end > prev_end) ? copy_end : prev_end;
        const uint32_t inval_len = (inval_hi > inval_lo) ? (inval_hi - inval_lo) : copied_bytes;

        (void)tk_image_registry_invalidate_range(&g_rt.registry,
                                                 tk_phys_to_kseg0(inval_lo),
                                                 inval_len,
                                                 TK_INVAL_CPU_WRITE);
        overlay_watch_set_range(inval_lo, inval_len);
        tk_mark_code(inval_lo, inval_len);
        overlay_loader_note_code_write();
        overlay_loader_clear_lazy_miss();

        g_rt.active_overlay = TK_IMG_NONE;
        g_rt.active_overlay_id_word = 0u;
        g_rt.active_overlay_size = 0u;
        g_rt.active_overlay_gen = 0u;
        memset(g_rt.active_overlay_sha256, 0, sizeof(g_rt.active_overlay_sha256));
        g_rt.active_overlay_digest_ok = false;
        g_rt.overlay_unknown_writes++;
        rt_unlock();
        psx_mod_counter_add("tk_runtime.overlay_unknown_write", 1u);
        return true;
    }

    const uint8_t *ovl_bytes = opt_copied_bytes;
    if (!ovl_bytes) {
        tk_read_guest_ram_bytes(TK_OVERLAY_SLOT_VA, g_rt.ovl_scratch, copied_bytes);
        ovl_bytes = g_rt.ovl_scratch;
    }

    const uint32_t ovl_id = tk_read_le32(ovl_bytes);
    const TkProgramId new_ovl = tk_runtime_hooks_program_from_overlay_id(ovl_id);
    const TkImageCatalogEntry *ovl_cat =
        (new_ovl != TK_IMG_NONE) ? tk_image_catalog_get(new_ovl) : NULL;
    const uint32_t verify_bytes =
        (ovl_cat && ovl_cat->mapped_size > 0u && copied_bytes > ovl_cat->mapped_size)
            ? ovl_cat->mapped_size
            : copied_bytes;

    uint8_t digest[TK_SHA256_BYTES];
    tk_sha256_compute(ovl_bytes, verify_bytes, digest);
    char digest_hex[TK_SHA256_HEX_LEN];
    tk_sha256_to_hex(digest, digest_hex);

    const uint32_t union_len = (prev_size > copied_bytes) ? prev_size : copied_bytes;
    const uint32_t stale_tail = (prev_size > copied_bytes) ? (prev_size - copied_bytes) : 0u;

    uint64_t new_gen = 0u;
    bool sha_matched = false;

    if (new_ovl != TK_IMG_NONE) {
        if (tk_image_registry_load_image(&g_rt.registry,
                                         new_ovl,
                                         TK_OVERLAY_SLOT_VA,
                                         ovl_bytes,
                                         verify_bytes,
                                         &new_gen)) {
            TkImageSlot slot;
            if (tk_image_registry_get_active_program(&g_rt.registry, new_ovl, &slot)) {
                sha_matched = slot.matches_expected_digest;
            }
        }
    } else {
        (void)tk_image_registry_invalidate_range(&g_rt.registry,
                                                 TK_OVERLAY_SLOT_VA,
                                                 union_len,
                                                 TK_INVAL_CPU_WRITE);
        g_rt.overlay_unknown_writes++;
    }

    overlay_watch_set_range(TK_OVERLAY_SLOT_PHYS, union_len);
    tk_mark_code(TK_OVERLAY_SLOT_PHYS, union_len);
    overlay_loader_note_code_write();
    overlay_loader_clear_lazy_miss();

    g_rt.active_overlay = new_ovl;
    g_rt.active_overlay_id_word = ovl_id;
    g_rt.active_overlay_size = (new_ovl != TK_IMG_NONE) ? copied_bytes : 0u;
    g_rt.active_overlay_gen = new_gen;
    memcpy(g_rt.active_overlay_sha256, digest, TK_SHA256_BYTES);
    g_rt.active_overlay_digest_ok = sha_matched;

    g_rt.overlay_loads++;
    if (stale_tail > 0u) {
        g_rt.overlay_stale_tail_invalidations++;
    }

    TkOverlayLoadEvent *ev = &g_rt.ovl_ring[g_rt.ovl_ring_seq % TK_RUNTIME_EVENT_LOG_CAP];
    ev->seq = ++g_rt.ovl_ring_seq;
    ev->vblank = (uint32_t)g_rt.vblank_count;
    ev->source = eff_source;
    ev->previous_overlay = prev_ovl;
    ev->new_overlay = new_ovl;
    ev->overlay_id_word = ovl_id;
    ev->dst_va = TK_OVERLAY_SLOT_VA;
    ev->copied_bytes = copied_bytes;
    ev->invalidated_bytes = union_len;
    ev->stale_tail_bytes = stale_tail;
    ev->caller_ra = caller_ra;
    ev->generation = new_gen;
    ev->sha256_matched = sha_matched;
    memcpy(ev->sha256_hex, digest_hex, TK_SHA256_HEX_LEN);
    rt_unlock();

    if (stale_tail > 0u) {
        psx_mod_counter_add("tk_runtime.overlay_stale_tail_inval", 1u);
    }
    psx_mod_counter_add("tk_runtime.overlay_load", 1u);
    return true;
}

/* =========================================================================
 * Guarded psxrecomp func_override & instruction hook callbacks
 * ========================================================================= */

/* SLUS_007.52 -> GAME.EXE Exec(0x8000F810, 1, NULL) at 0x801B2000 */
static int tk_ov_slus_exec(CPUState *cpu) {
    if (!cpu) {
        return 0;
    }
    const uint32_t hdr_addr = cpu->gpr[4];
    const uint32_t caller_ra = cpu->gpr[31];
    const uint32_t callsite = (g_rt.pending_exec_callsite != 0u)
        ? g_rt.pending_exec_callsite
        : ((caller_ra >= 8u) ? (caller_ra - 8u) : TK_SLUS_EXEC_CALLSITE_PC);

    /* Inspect struct EXEC header at hdr_addr: +0x00=pc0, +0x08=t_addr, +0x0C=t_size */
    uint32_t pc0 = 0u;
    uint32_t t_addr = 0u;
    uint32_t t_size = 0u;
    uint32_t hdr_phys = 0u;
    if ((hdr_addr & 3u) == 0u &&
        tk_addr_to_phys_ram(hdr_addr, &hdr_phys) &&
        hdr_phys <= TK_PS1_RAM_SIZE - 16u) {
        pc0 = psx_host_read_word(hdr_addr + 0x00u);
        t_addr = psx_host_read_word(hdr_addr + 0x08u);
        t_size = psx_host_read_word(hdr_addr + 0x0Cu);
    }

    if (pc0 == TK_GAME_ENTRY_PC ||
        (t_addr == TK_GAME_LOAD_ADDR && t_size == TK_GAME_PAYLOAD_SIZE)) {
        (void)tk_runtime_hooks_on_exec_transition(TK_IMG_MAIN_GAME,
                                                  callsite,
                                                  pc0 ? pc0 : TK_GAME_ENTRY_PC,
                                                  t_addr ? t_addr : TK_GAME_LOAD_ADDR,
                                                  t_size ? t_size : TK_GAME_PAYLOAD_SIZE,
                                                  NULL);
    }
    /* Decline (return 0): BIOS Exec runs untouched with exact original timing. */
    return 0;
}

/* GAME.EXE -> SLUS_007.52 Exec(0x8019F810, 1, NULL) at 0x800799C8 */
static int tk_ov_game_exec(CPUState *cpu) {
    if (!cpu) {
        return 0;
    }
    const uint32_t hdr_addr = cpu->gpr[4];
    const uint32_t caller_ra = cpu->gpr[31];
    const uint32_t callsite = (g_rt.pending_exec_callsite != 0u)
        ? g_rt.pending_exec_callsite
        : ((caller_ra >= 8u) ? (caller_ra - 8u) : TK_GAME_EXEC_CALLSITE_PC);

    uint32_t pc0 = 0u;
    uint32_t t_addr = 0u;
    uint32_t t_size = 0u;
    uint32_t hdr_phys = 0u;
    if ((hdr_addr & 3u) == 0u &&
        tk_addr_to_phys_ram(hdr_addr, &hdr_phys) &&
        hdr_phys <= TK_PS1_RAM_SIZE - 16u) {
        pc0 = psx_host_read_word(hdr_addr + 0x00u);
        t_addr = psx_host_read_word(hdr_addr + 0x08u);
        t_size = psx_host_read_word(hdr_addr + 0x0Cu);
    }

    if (pc0 == TK_SLUS_ENTRY_PC ||
        (t_addr == TK_SLUS_LOAD_ADDR && t_size == TK_SLUS_PAYLOAD_SIZE)) {
        (void)tk_runtime_hooks_on_exec_transition(TK_IMG_BOOT_SLUS,
                                                  callsite,
                                                  pc0 ? pc0 : TK_SLUS_ENTRY_PC,
                                                  t_addr ? t_addr : TK_SLUS_LOAD_ADDR,
                                                  t_size ? t_size : TK_SLUS_PAYLOAD_SIZE,
                                                  NULL);
    }
    return 0;
}

/* Entry confirmation hooks (catch cold boot or direct entry into SLUS / GAME) */
static int tk_ov_slus_entry(CPUState *cpu) {
    (void)cpu;
    if (g_rt.active_resident != TK_IMG_BOOT_SLUS || tk_match_active()) {     /* a match: always, for this sets marks and the others may remember something else */
        (void)tk_runtime_hooks_on_exec_transition(TK_IMG_BOOT_SLUS,
                                                  TK_SLUS_ENTRY_PC,
                                                  TK_SLUS_ENTRY_PC,
                                                  TK_SLUS_LOAD_ADDR,
                                                  TK_SLUS_PAYLOAD_SIZE,
                                                  NULL);
    }
    return 0;
}

static int tk_ov_game_entry(CPUState *cpu) {
    (void)cpu;
    if (g_rt.active_resident != TK_IMG_MAIN_GAME || tk_match_active()) {
        (void)tk_runtime_hooks_on_exec_transition(TK_IMG_MAIN_GAME,
                                                  TK_GAME_ENTRY_PC,
                                                  TK_GAME_ENTRY_PC,
                                                  TK_GAME_LOAD_ADDR,
                                                  TK_GAME_PAYLOAD_SIZE,
                                                  NULL);
    }
    return 0;
}

/* GAME.EXE memcpy (0x80079BF8) wrap: intercepts copies into [0x800EEC90, 0x800F4650) */
static int tk_ov_game_memcpy(CPUState *cpu) {
    if (!cpu) {
        return 0;
    }
    const uint32_t dst = cpu->gpr[4];
    const uint32_t len = cpu->gpr[6];
    const uint32_t caller_ra = cpu->gpr[31];

    /* GAME.EXE 0x80079BF8 begins with beq a0,zero and blez a2: NULL dst or signed len <= 0 is a no-op. */
    uint32_t dst_phys = 0u;
    if (dst == 0u || (int32_t)len <= 0 || !tk_addr_write_to_phys_ram(dst, &dst_phys)) {
        return 0;
    }

    const uint64_t end64 = (uint64_t)dst_phys + (uint64_t)len;
    const uint32_t dst_end = (end64 > (uint64_t)TK_PS1_RAM_SIZE)
        ? TK_PS1_RAM_SIZE
        : (uint32_t)end64;

    if (!tk_ranges_overlap_u32(dst_phys, dst_end,
                               TK_OVERLAY_SLOT_PHYS, TK_OVERLAY_SLOT_END_PHYS)) {
        /* Fast path: non-overlay memcpy runs natively with zero overhead. */
        return 0;
    }

    /* Wrap original memcpy with FO_CREDIT_SELF so guest cycles and byte-copy
     * side effects remain 100% authentic, then immediately invalidate & hash
     * BEFORE control returns to 0x8001BDAC (jal 0x800EF634) or 0x80016764! */
    func_override_call_original(cpu);
    (void)tk_runtime_hooks_on_overlay_copy(dst, len, caller_ra, TK_OVL_SOURCE_UNKNOWN, NULL);
    return 1;
}

/* Guarded instruction pre-hooks for manifest-selected sites */
static void tk_insn_on_slus_exec(CPUState *cpu, uint32_t addr) {
    (void)cpu;
    g_rt.pending_exec_callsite = addr;
}

static void tk_insn_on_game_return(CPUState *cpu, uint32_t addr) {
    (void)cpu;
    g_rt.pending_exec_callsite = addr;
}

static void tk_insn_on_practice_setup(CPUState *cpu, uint32_t addr) {
    (void)cpu;
    (void)addr;
    g_rt.pending_ovl_source = TK_OVL_SOURCE_PRACTICE_SITE;
}

static void tk_insn_on_kill_setup(CPUState *cpu, uint32_t addr) {
    (void)cpu;
    (void)addr;
    g_rt.pending_ovl_source = TK_OVL_SOURCE_KILL_SITE;
}

/* =========================================================================
 * VBlank & Savestate lifecycle observers
 * ========================================================================= */

void tk_runtime_hooks_on_vblank(void) {
    bool slus_active = false;
    rt_lock();
    if (!g_rt.initialized) {
        (void)tk_runtime_hooks_init();
    }
    g_rt.vblank_count++;

    s_watching = true;
    if (g_rt.active_resident == TK_IMG_MAIN_GAME) {
        const uint32_t live_word = psx_host_read_word(TK_OVERLAY_SLOT_VA);
        if (live_word != g_rt.active_overlay_id_word) {
            if (live_word >= TK_OVL_ID_KTOR && live_word <= TK_OVL_ID_PRACTICE) {
                const TkProgramId detected = tk_runtime_hooks_program_from_overlay_id(live_word);
                const TkImageCatalogEntry *cat = tk_image_catalog_get(detected);
                if (cat && cat->mapped_size > 0u && cat->mapped_size <= TK_OVERLAY_SLOT_MAX_BYTES) {
                    (void)tk_runtime_hooks_on_overlay_copy(TK_OVERLAY_SLOT_VA,
                                                           cat->mapped_size,
                                                           0u,
                                                           TK_OVL_SOURCE_VBLANK_WATCH,
                                                           NULL);
                }
            } else if (g_rt.active_overlay != TK_IMG_NONE) {
                tk_clear_active_overlay_state(g_rt.active_overlay_size, TK_INVAL_CPU_WRITE);
                g_rt.overlay_unknown_writes++;
            }
        }
    }
    s_watching = false;
    slus_active = (g_rt.active_resident == TK_IMG_BOOT_SLUS ||
                   g_rt.active_resident == TK_IMG_NONE);
    rt_unlock();

    /* Invoke PC Save orchestration OUTSIDE rt_lock so UI callbacks never invert locks. */
    /* In a match the cards are the host's: this player's own saves stay out of it. */
    tk_pc_save_on_vblank(slus_active && !tk_match_active());
}

static uint32_t tk_restored_gp(void) {
#if defined(THRILL_KILL_TESTING)
    return 0u;
#else
    return debug_cpu_ptr ? debug_cpu_ptr->gpr[28] : 0u;
#endif
}

static bool s_mc_importing = false;

void tk_runtime_hooks_on_savestate_loaded(void) {
    rt_lock();
    if (!g_rt.initialized) {
        (void)tk_runtime_hooks_init();
    }
    g_rt.savestate_reloads++;
    (void)tk_image_registry_on_savestate_reload(&g_rt.registry);
    g_rt.active_resident = TK_IMG_NONE;
    s_slot_holds = TK_IMG_NONE;
    g_rt.active_resident_gen = 0u;
    g_rt.active_overlay = TK_IMG_NONE;
    g_rt.active_overlay_id_word = 0u;
    g_rt.active_overlay_size = 0u;
    g_rt.active_overlay_gen = 0u;
    memset(g_rt.active_overlay_sha256, 0, sizeof(g_rt.active_overlay_sha256));
    g_rt.active_overlay_digest_ok = false;

    bool slus_resident = false;
    /* Probe restored RAM to re-establish active resident EXE and overlay slot.
     * Both programs can still be in RAM; the global pointer tells which runs. */
    if (tk_restored_gp() != TK_SLUS_SAVE_GP_BASE &&
        psx_host_read_word(TK_GAME_ENTRY_PC) == k_guard_game_entry[0] &&
        psx_host_read_word(TK_GAME_ENTRY_PC + 4u) == k_guard_game_entry[1]) {
        (void)tk_runtime_hooks_on_exec_transition(TK_IMG_MAIN_GAME,
                                                  0u,
                                                  TK_GAME_ENTRY_PC,
                                                  TK_GAME_LOAD_ADDR,
                                                  TK_GAME_PAYLOAD_SIZE,
                                                  NULL);
        const uint32_t ovl_word = psx_host_read_word(TK_OVERLAY_SLOT_VA);
        const TkProgramId ovl = tk_runtime_hooks_program_from_overlay_id(ovl_word);
        const TkImageCatalogEntry *cat = tk_image_catalog_get(ovl);
        if (cat && cat->mapped_size > 0u && cat->mapped_size <= TK_OVERLAY_SLOT_MAX_BYTES) {
            (void)tk_runtime_hooks_on_overlay_copy(TK_OVERLAY_SLOT_VA,
                                                   cat->mapped_size,
                                                   0u,
                                                   TK_OVL_SOURCE_SAVESTATE,
                                                   NULL);
        }
    } else if (psx_host_read_word(TK_SLUS_ENTRY_PC) == k_guard_slus_entry[0] &&
               psx_host_read_word(TK_SLUS_ENTRY_PC + 4u) == k_guard_slus_entry[1]) {
        slus_resident = true;
        (void)tk_runtime_hooks_on_exec_transition(TK_IMG_BOOT_SLUS,
                                                  0u,
                                                  TK_SLUS_ENTRY_PC,
                                                  TK_SLUS_LOAD_ADDR,
                                                  TK_SLUS_PAYLOAD_SIZE,
                                                  NULL);
    }
    rt_unlock();

    tk_pc_save_on_savestate_loaded(slus_resident);
    psx_mod_counter_add("tk_runtime.savestate_resync", 1u);
}

/* =========================================================================
 * Safe Memory Card Persistence Bridge (tk_memcard_safe <-> memcard.h)
 * ========================================================================= */

static int tk_mc_extension_load_cb(int card,
                                   const uint8_t *base,
                                   const uint8_t *tail,
                                   uint32_t tail_size) {
    (void)tail;
    (void)tail_size;
    if (card < 0 || card >= TK_MC_SLOT_COUNT || !base) {
        return 0;
    }

    TkMcInspection info;
    const TkMcState st = tk_memcard_classify_image(base, TK_MC_IMAGE_SIZE, &info);
    rt_lock();
    g_rt.mc_stats.load_inspections[card]++;
    g_rt.mc_stats.slot_state[card] = st;
    g_rt.mc_stats.last_result[card] = TK_MC_OK;
    rt_unlock();

    /* NEVER silently format corrupt/unformatted cards: let original guest flow
     * see the authentic state while recording diagnostics cleanly.
     * If slot 0 holds a valid legacy Thrill Kill save and Slot 1 PC save is empty,
     * silently migrate (read-only) into slot1.tksave so zero progress is lost. */
    if (card == 0 && (st == TK_MC_VALID || st == TK_MC_FULL)) {
        (void)tk_pc_save_try_migrate_mcd_image(base, TK_MC_IMAGE_SIZE);
    }
    psx_mod_counter_add("tk_runtime.memcard_load_verify", 1u);
    return 0;
}

static int tk_mc_extension_save_cb(int card,
                                   const uint8_t *base,
                                   uint8_t *tail,
                                   uint32_t capacity) {
    (void)tail;
    (void)capacity;
    if (card < 0 || card >= TK_MC_SLOT_COUNT || !base) {
        return -1;
    }
    rt_lock();
    const bool importing = s_mc_importing;
    rt_unlock();
    if (importing) {
        /* Format/restore already committed card.mcr atomically; avoid double
         * flush or double .bak1 rotation while syncing live memcard RAM. */
        return 0;
    }

    const TkMcResult res = tk_runtime_hooks_memcard_on_flush(card, base, TK_MC_IMAGE_SIZE);
    if (res != TK_MC_OK) {
        /* Abort flush before psxrecomp overwrites live card on disk! */
        return -1;
    }
    /* Return 0 tail bytes: preserves standard 100% compatible 128 KiB raw card. */
    return 0;
}

TkMcResult tk_runtime_hooks_memcard_bind(const char *base_profiles_dir,
                                         const char *profile_name,
                                         const char *revision_key,
                                         const char *disposable_cache_dir,
                                         const char *savestate_dir) {
    rt_lock();
    if (!g_rt.initialized) {
        (void)tk_runtime_hooks_init();
    }
    if (!base_profiles_dir || !profile_name || !revision_key) {
        rt_unlock();
        return TK_MC_ERR_INVALID_ARG;
    }

    for (int s = 0; s < TK_MC_SLOT_COUNT; ++s) {
        TkMcSlotPaths paths;
        TkMcResult pr = tk_memcard_build_paths(base_profiles_dir,
                                               profile_name,
                                               revision_key,
                                               s,
                                               &paths);
        if (pr != TK_MC_OK) {
            g_rt.mc_stats.last_result[s] = pr;
            rt_unlock();
            return pr;
        }
        TkMcResult ir = tk_memcard_check_path_isolation(paths.card_dir,
                                                        disposable_cache_dir,
                                                        savestate_dir);
        if (ir != TK_MC_OK) {
            g_rt.mc_stats.last_result[s] = ir;
            rt_unlock();
            return ir;
        }

        TkMcResult or_res = tk_memcard_open_slot(&g_rt.mc_slots[s],
                                                 base_profiles_dir,
                                                 profile_name,
                                                 revision_key,
                                                 s);
        g_rt.mc_stats.last_result[s] = or_res;
        if (or_res != TK_MC_OK) {
            g_rt.mc_stats.slots_bound[s] = false;
            rt_unlock();
            return or_res;
        }
        g_rt.mc_stats.slots_bound[s] = true;
        g_rt.mc_stats.slot_state[s] = g_rt.mc_slots[s].state;
    }

    rt_unlock();
    return TK_MC_OK;
}

void tk_runtime_hooks_memcard_install_codec(void) {
    if (tk_match_active()) return;     /* the match brings its own cards */
    rt_lock();
    if (!g_rt.initialized) {
        (void)tk_runtime_hooks_init();
    }
    memcard_set_extension_codec(tk_mc_extension_load_cb, tk_mc_extension_save_cb);
    g_rt.mc_stats.codec_installed = true;
    rt_unlock();
}

TkMcResult tk_runtime_hooks_memcard_on_flush(int slot_index,
                                             const uint8_t *image,
                                             size_t size) {
    rt_lock();
    if (!g_rt.initialized) {
        (void)tk_runtime_hooks_init();
    }
    if (slot_index < 0 || slot_index >= TK_MC_SLOT_COUNT) {
        rt_unlock();
        return TK_MC_ERR_SLOT_OUT_OF_RANGE;
    }
    if (!image) {
        rt_unlock();
        return TK_MC_ERR_INVALID_ARG;
    }

    TkMcInspection info;
    const TkMcState st = tk_memcard_classify_image(image, size, &info);
    g_rt.mc_stats.slot_state[slot_index] = st;

    if (st != TK_MC_VALID && st != TK_MC_BLANK && st != TK_MC_FULL) {
        g_rt.mc_stats.rejected_corrupt[slot_index]++;
        g_rt.mc_stats.last_result[slot_index] =
            (st == TK_MC_UNFORMATTED) ? TK_MC_ERR_UNFORMATTED : TK_MC_ERR_CORRUPT;
        const TkMcResult err = g_rt.mc_stats.last_result[slot_index];
        rt_unlock();
        psx_mod_counter_add("tk_runtime.memcard_reject_corrupt", 1u);
        return err;
    }

    bool do_mirror = false;
    if (!g_rt.mc_stats.slots_bound[slot_index]) {
        do_mirror = (slot_index == 0 && (st == TK_MC_VALID || st == TK_MC_FULL));
        g_rt.mc_stats.atomic_commits[slot_index]++;
        g_rt.mc_stats.last_result[slot_index] = TK_MC_OK;
        rt_unlock();
        if (do_mirror) {
            (void)tk_pc_save_mirror_from_mcd_image(image, size);
        }
        return TK_MC_OK;
    }

    const TkMcResult res = tk_memcard_commit_image(&g_rt.mc_slots[slot_index], image, size);
    g_rt.mc_stats.last_result[slot_index] = res;
    if (res == TK_MC_OK) {
        do_mirror = (slot_index == 0 && (st == TK_MC_VALID || st == TK_MC_FULL));
        g_rt.mc_stats.atomic_commits[slot_index]++;
        g_rt.mc_stats.slot_state[slot_index] = g_rt.mc_slots[slot_index].state;
    } else if (res == TK_MC_ERR_READ_ONLY) {
        g_rt.mc_stats.rejected_readonly[slot_index]++;
        g_rt.mc_stats.slot_state[slot_index] = TK_MC_READ_ONLY;
    } else if (res == TK_MC_ERR_CORRUPT || res == TK_MC_ERR_UNFORMATTED) {
        g_rt.mc_stats.rejected_corrupt[slot_index]++;
    } else {
        g_rt.mc_stats.io_errors[slot_index]++;
    }
    rt_unlock();

    if (res == TK_MC_OK) {
        if (do_mirror) {
            (void)tk_pc_save_mirror_from_mcd_image(image, size);
        }
        psx_mod_counter_add("tk_runtime.memcard_atomic_commit", 1u);
    } else if (res == TK_MC_ERR_READ_ONLY) {
        psx_mod_counter_add("tk_runtime.memcard_reject_readonly", 1u);
    }
    return res;
}

void tk_runtime_hooks_memcard_get_stats(TkRuntimeMemcardHookStats *out) {
    if (!out) {
        return;
    }
    rt_lock();
    *out = g_rt.mc_stats;
    rt_unlock();
}

TkMemcardSlot *tk_runtime_hooks_memcard_slot(int slot_index) {
    rt_lock();
    TkMemcardSlot *slot = (slot_index >= 0 && slot_index < TK_MC_SLOT_COUNT &&
                           g_rt.mc_stats.slots_bound[slot_index])
        ? &g_rt.mc_slots[slot_index]
        : NULL;
    rt_unlock();
    return slot;
}

bool tk_runtime_hooks_memcard_inspect(int slot_index,
                                      TkMcInspection *out_ins,
                                      bool *out_loaded) {
    if (slot_index < 0 || slot_index >= TK_MC_SLOT_COUNT) return false;
    rt_lock();
    if (!g_rt.mc_stats.slots_bound[slot_index] ||
        g_rt.mc_slots[slot_index].paths.card_path[0] == '\0') {
        rt_unlock();
        return false;
    }
    TkMemcardSlot *slot = &g_rt.mc_slots[slot_index];
    (void)tk_memcard_refresh_slot(slot);
    if (out_ins) *out_ins = slot->last_inspection;
    if (out_loaded) *out_loaded = slot->loaded;
    rt_unlock();
    return true;
}

bool tk_runtime_hooks_memcard_is_dirty(int slot_index) {
    if (slot_index < 0 || slot_index >= TK_MC_SLOT_COUNT) return false;
    rt_lock();
    const bool dirty = g_rt.mc_stats.slots_bound[slot_index] &&
                       g_rt.mc_slots[slot_index].dirty;
    rt_unlock();
    return dirty;
}

TkMcResult tk_runtime_hooks_memcard_format(int slot_index,
                                           bool confirmed,
                                           uint8_t *out_image,
                                           size_t out_cap) {
    if (!confirmed || slot_index < 0 || slot_index >= TK_MC_SLOT_COUNT) {
        return TK_MC_ERR_INVALID_ARG;
    }
    rt_lock();
    if (!g_rt.mc_stats.slots_bound[slot_index] ||
        g_rt.mc_slots[slot_index].paths.card_path[0] == '\0') {
        rt_unlock();
        return TK_MC_ERR_INVALID_ARG;
    }
    TkMemcardSlot *slot = &g_rt.mc_slots[slot_index];
    const TkMcResult res = tk_memcard_format_slot(slot, confirmed);
    g_rt.mc_stats.last_result[slot_index] = res;
    if (res == TK_MC_OK) {
        g_rt.mc_stats.slot_state[slot_index] = slot->last_inspection.state;
        if (out_image && out_cap >= TK_MC_IMAGE_SIZE) {
            memcpy(out_image, slot->image, TK_MC_IMAGE_SIZE);
        }
    }
    rt_unlock();
    return res;
}

TkMcResult tk_runtime_hooks_memcard_restore_backup(int slot_index,
                                                   int backup_index,
                                                   bool confirmed,
                                                   uint8_t *out_image,
                                                   size_t out_cap) {
    if (!confirmed || slot_index < 0 || slot_index >= TK_MC_SLOT_COUNT) {
        return TK_MC_ERR_INVALID_ARG;
    }
    rt_lock();
    if (!g_rt.mc_stats.slots_bound[slot_index] ||
        g_rt.mc_slots[slot_index].paths.card_path[0] == '\0') {
        rt_unlock();
        return TK_MC_ERR_INVALID_ARG;
    }
    TkMemcardSlot *slot = &g_rt.mc_slots[slot_index];
    const TkMcResult res = tk_memcard_restore_backup(slot, backup_index, confirmed);
    g_rt.mc_stats.last_result[slot_index] = res;
    if (res == TK_MC_OK) {
        g_rt.mc_stats.slot_state[slot_index] = slot->last_inspection.state;
        if (out_image && out_cap >= TK_MC_IMAGE_SIZE) {
            memcpy(out_image, slot->image, TK_MC_IMAGE_SIZE);
        }
    }
    rt_unlock();
    return res;
}

void tk_runtime_hooks_memcard_set_importing(bool importing) {
    rt_lock();
    s_mc_importing = importing;
    rt_unlock();
}

/* =========================================================================
 * Coverage Telemetry & JSON Export
 * ========================================================================= */

void tk_runtime_hooks_get_coverage(TkRuntimeCoverageSnapshot *out) {
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    rt_lock();
    if (!g_rt.initialized) {
        (void)tk_runtime_hooks_init();
    }

    memcpy(out->revision_id, g_rt.registry.revision_id, TK_REVISION_ID_MAX);
    out->active_resident_program = g_rt.active_resident;
    out->active_overlay_program = g_rt.active_overlay;
    out->active_overlay_id_word = g_rt.active_overlay_id_word;
    out->active_overlay_size = g_rt.active_overlay_size;
    out->active_resident_generation = g_rt.active_resident_gen;
    out->active_overlay_generation = g_rt.active_overlay_gen;
    tk_sha256_to_hex(g_rt.active_overlay_sha256, out->active_overlay_sha256);
    out->active_overlay_digest_verified = g_rt.active_overlay_digest_ok;

    out->vblank_count = g_rt.vblank_count;
    out->exec_transitions = g_rt.exec_transitions;
    out->slus_to_game_count = g_rt.slus_to_game_count;
    out->game_to_slus_count = g_rt.game_to_slus_count;
    out->overlay_loads = g_rt.overlay_loads;
    out->overlay_stale_tail_invalidations = g_rt.overlay_stale_tail_invalidations;
    out->overlay_unknown_writes = g_rt.overlay_unknown_writes;
    out->savestate_reloads = g_rt.savestate_reloads;
    out->memcard = g_rt.mc_stats;
    rt_unlock();

    /* Sync live counters from psxrecomp runtime subsystems. */
    psx_execution_counts(&out->native_instructions,
                         &out->interpreted_instructions,
                         &out->missed_instructions);

    uint32_t loads = 0u, invals = 0u, unreg = 0u, lw_pc = 0u, lw_addr = 0u, lw_sz = 0u, revals = 0u;
    uint64_t disp_nat = 0u, disp_int = 0u, stale_blk = 0u;
    int regions = 0;
    overlay_loader_get_counters(&loads, &invals, &unreg,
                                &disp_nat, &disp_int, &stale_blk,
                                &lw_pc, &lw_addr, &lw_sz,
                                &regions, &revals);
#if defined(PSX_HAS_OVERLAY_DISPATCH) && !defined(THRILL_KILL_TESTING)
    {
        extern uint32_t psx_overlay_static_entry_count(void);
        extern int psx_overlay_static_entry_stats(uint32_t, uint32_t *, uint32_t *, uint64_t *);
        const uint32_t n = psx_overlay_static_entry_count();
        for (uint32_t i = 0u; i < n; ++i) {
            uint32_t addr = 0u;
            uint64_t hits = 0u;
            if (!psx_overlay_static_entry_stats(i, &addr, NULL, &hits)) break;
            const uint32_t phys = addr & 0x1FFFFFFFu;
            if (phys >= TK_OVERLAY_SLOT_PHYS && phys < TK_OVERLAY_SLOT_END_PHYS) {
                disp_nat += hits;
            }
        }
    }
#endif
    out->overlay_loader_loads = loads;
    out->overlay_loader_invalidations = invals;
    out->overlay_loader_revalidations = revals;
    out->overlay_native_dispatches = disp_nat;
    out->overlay_interp_dispatches = disp_int;
    out->overlay_stale_blocked = stale_blk;
    out->dirty_ram_blocks = g_dirty_ram_blocks_run;
    out->dirty_ram_insns = g_dirty_ram_insns_run;
}

typedef struct TkJsonBuf {
    char  *data;
    size_t cap;
    size_t len;
    bool   overflow;
} TkJsonBuf;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void tk_jbuf_appendf(TkJsonBuf *jb, const char *fmt, ...) {
    if (!jb) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    const size_t avail = (jb->data && jb->len < jb->cap) ? (jb->cap - jb->len) : 0u;
    int n = vsnprintf((jb->data && avail > 0u) ? (jb->data + jb->len) : NULL, avail, fmt, ap);
    va_end(ap);
    if (n < 0) {
        jb->overflow = true;
        return;
    }
    if (!jb->data || (size_t)n >= avail) {
        jb->overflow = true;
    }
    jb->len += (size_t)n;
}

static bool tk_export_coverage_json_internal(char *buf,
                                             size_t buf_cap,
                                             size_t *out_len,
                                             bool include_registry) {
    TkRuntimeCoverageSnapshot snap;
    char *reg_json = NULL;
    size_t reg_len = 0u;

    rt_lock();
    tk_runtime_hooks_get_coverage(&snap);

    /* Snapshot registry JSON under rt_lock so reset/shutdown cannot race heap arrays. */
    (void)tk_image_registry_export_coverage_json(&g_rt.registry, NULL, 0u, &reg_len);
    if (include_registry) {
        const size_t reg_alloc = (reg_len + 1u < 3u) ? 3u : (reg_len + 1u);
        reg_json = (char *)malloc(reg_alloc);
        if (!reg_json) {
            rt_unlock();
            return false;
        }
        if (!tk_image_registry_export_coverage_json(&g_rt.registry, reg_json, reg_alloc, NULL)) {
            snprintf(reg_json, reg_alloc, "{}");
        }
    }
    rt_unlock();

    char compact_reg[96];
    if (!reg_json) {
        (void)snprintf(compact_reg, sizeof(compact_reg),
                       "{\"omitted\":true,\"full_bytes\":%zu}", reg_len);
    }

    const TkImageCatalogEntry *res_cat = tk_image_catalog_get(snap.active_resident_program);
    const TkImageCatalogEntry *ovl_cat = tk_image_catalog_get(snap.active_overlay_program);

    TkJsonBuf jb;
    jb.data = buf;
    jb.cap = buf_cap;
    jb.len = 0u;
    jb.overflow = false;

    tk_jbuf_appendf(&jb,
        "{\n"
        "  \"plugin\": \"%s\",\n"
        "  \"revision\": \"%s\",\n"
        "  \"active_resident\": {\"program_id\": %u, \"path\": \"%s\", \"generation\": %llu},\n"
        "  \"active_overlay\": {\"program_id\": %u, \"path\": \"%s\", \"id_word\": \"0x%02X\", "
        "\"size\": %u, \"generation\": %llu, \"sha256\": \"%s\", \"verified\": %s},\n"
        "  \"transitions\": {\"vblanks\": %llu, \"exec_total\": %llu, \"slus_to_game\": %llu, "
        "\"game_to_slus\": %llu, \"overlay_loads\": %llu, \"stale_tail_invalidations\": %llu, "
        "\"unknown_writes\": %llu, \"savestate_reloads\": %llu},\n"
        "  \"execution\": {\"native_insns\": %llu, \"interpreted_insns\": %llu, \"missed_insns\": %llu, "
        "\"overlay_native_dispatches\": %llu, \"overlay_interp_dispatches\": %llu, "
        "\"overlay_stale_blocked\": %llu, \"loader_loads\": %u, \"loader_invalidations\": %u, "
        "\"loader_revalidations\": %u, \"dirty_ram_blocks\": %llu, \"dirty_ram_insns\": %llu},\n"
        "  \"memcard\": {\"codec_installed\": %s, \"slot0_commits\": %llu, \"slot0_reject_corrupt\": %llu, "
        "\"slot0_reject_readonly\": %llu, \"slot0_state\": \"%s\", "
        "\"slot1_commits\": %llu, \"slot1_reject_corrupt\": %llu, "
        "\"slot1_reject_readonly\": %llu, \"slot1_state\": \"%s\"},\n"
        "  \"image_registry\": %s\n"
        "}\n",
        TK_PLUGIN_ID_RUNTIME_HOOKS,
        snap.revision_id,
        (unsigned)snap.active_resident_program,
        res_cat ? res_cat->disc_path : "<none>",
        (unsigned long long)snap.active_resident_generation,
        (unsigned)snap.active_overlay_program,
        ovl_cat ? ovl_cat->disc_path : "<none>",
        snap.active_overlay_id_word,
        snap.active_overlay_size,
        (unsigned long long)snap.active_overlay_generation,
        snap.active_overlay_sha256,
        snap.active_overlay_digest_verified ? "true" : "false",
        (unsigned long long)snap.vblank_count,
        (unsigned long long)snap.exec_transitions,
        (unsigned long long)snap.slus_to_game_count,
        (unsigned long long)snap.game_to_slus_count,
        (unsigned long long)snap.overlay_loads,
        (unsigned long long)snap.overlay_stale_tail_invalidations,
        (unsigned long long)snap.overlay_unknown_writes,
        (unsigned long long)snap.savestate_reloads,
        (unsigned long long)snap.native_instructions,
        (unsigned long long)snap.interpreted_instructions,
        (unsigned long long)snap.missed_instructions,
        (unsigned long long)snap.overlay_native_dispatches,
        (unsigned long long)snap.overlay_interp_dispatches,
        (unsigned long long)snap.overlay_stale_blocked,
        snap.overlay_loader_loads,
        snap.overlay_loader_invalidations,
        snap.overlay_loader_revalidations,
        (unsigned long long)snap.dirty_ram_blocks,
        (unsigned long long)snap.dirty_ram_insns,
        snap.memcard.codec_installed ? "true" : "false",
        (unsigned long long)snap.memcard.atomic_commits[0],
        (unsigned long long)snap.memcard.rejected_corrupt[0],
        (unsigned long long)snap.memcard.rejected_readonly[0],
        tk_memcard_state_str(snap.memcard.slot_state[0]),
        (unsigned long long)snap.memcard.atomic_commits[1],
        (unsigned long long)snap.memcard.rejected_corrupt[1],
        (unsigned long long)snap.memcard.rejected_readonly[1],
        tk_memcard_state_str(snap.memcard.slot_state[1]),
        reg_json ? reg_json : compact_reg);

    free(reg_json);

    if (out_len) {
        *out_len = jb.len;
    }
    if (!buf || buf_cap == 0u) {
        return true;
    }
    if (jb.overflow) {
        buf[buf_cap - 1u] = '\0';
        return false;
    }
    return true;
}

bool tk_runtime_hooks_export_coverage_json(char *buf,
                                           size_t buf_cap,
                                           size_t *out_len) {
    return tk_export_coverage_json_internal(buf, buf_cap, out_len, true);
}

bool tk_runtime_hooks_write_coverage_report(const char *path) {
    if (!path || !path[0]) {
        return false;
    }
    rt_lock();
    size_t needed = 0u;
    if (!tk_runtime_hooks_export_coverage_json(NULL, 0u, &needed) || needed == 0u) {
        rt_unlock();
        return false;
    }
    char *json = (char *)malloc(needed + 1u);
    if (!json) {
        rt_unlock();
        return false;
    }
    bool ok = tk_runtime_hooks_export_coverage_json(json, needed + 1u, &needed);
    rt_unlock();
    if (ok) {
#ifdef _WIN32
        FILE *f = rt_fopen_utf8(path, L"wb");
#else
        FILE *f = fopen(path, "wb");
#endif
        if (!f) {
            ok = false;
        } else {
            ok = (fwrite(json, 1u, needed, f) == needed);
            if (fclose(f) != 0) {
                ok = false;
            }
        }
    }
    free(json);
    return ok;
}

/* Debug TCP command handler: {"cmd":"mod_cmd","name":"tk_coverage","args":"..."} */
static int tk_cmd_coverage_cb(const char *args, char *reply, int cap) {
    if (!reply || cap <= 0) {
        return -1;
    }
    reply[0] = '\0';
    if (args && strncmp(args, "write ", 6u) == 0 && args[6] != '\0') {
        const bool ok = tk_runtime_hooks_write_coverage_report(args + 6);
        (void)snprintf(reply, (size_t)cap, "{\"written\":%s}", ok ? "true" : "false");
        return ok ? 0 : -1;
    }
    size_t len = 0u;
    bool ok = tk_export_coverage_json_internal(reply, (size_t)cap, &len, true);
    if (!ok) {
        ok = tk_export_coverage_json_internal(reply, (size_t)cap, &len, false);
    }
    reply[cap - 1] = '\0';
    return ok ? 0 : -1;
}

/* =========================================================================
 * Accessors & Lifecycle
 * ========================================================================= */

TkImageRegistry *tk_runtime_hooks_registry(void) {
    rt_lock();
    if (!g_rt.initialized) {
        (void)tk_runtime_hooks_init();
    }
    rt_unlock();
    return &g_rt.registry;
}

size_t tk_runtime_hooks_get_overlay_events(TkOverlayLoadEvent *out,
                                           size_t max_events,
                                           uint64_t *out_total) {
    rt_lock();
    if (out_total) {
        *out_total = g_rt.ovl_ring_seq;
    }
    if (!out || max_events == 0u || g_rt.ovl_ring_seq == 0u) {
        rt_unlock();
        return 0u;
    }
    const uint64_t total = g_rt.ovl_ring_seq;
    const size_t avail = (total < TK_RUNTIME_EVENT_LOG_CAP)
        ? (size_t)total
        : (size_t)TK_RUNTIME_EVENT_LOG_CAP;
    const size_t take = (avail < max_events) ? avail : max_events;
    const uint64_t start_seq = total - (uint64_t)take;
    for (size_t i = 0u; i < take; ++i) {
        out[i] = g_rt.ovl_ring[(start_seq + i) % TK_RUNTIME_EVENT_LOG_CAP];
    }
    rt_unlock();
    return take;
}

bool tk_runtime_hooks_install_overrides(void) {
    rt_lock();
    if (!g_rt.initialized) {
        (void)tk_runtime_hooks_init();
    }
    if (g_rt.overrides_installed) {
        rt_unlock();
        return true;
    }

    const int r1 = func_override_add_guarded("tk.slus.exec", TK_SLUS_EXEC_STUB_PC,
                                             tk_ov_slus_exec, k_guard_exec_stub, 4, FO_CREDIT_SELF);
    const int r2 = func_override_add_guarded("tk.game.exec", TK_GAME_EXEC_STUB_PC,
                                             tk_ov_game_exec, k_guard_exec_stub, 4, FO_CREDIT_SELF);
    const int r3 = func_override_add_guarded("tk.slus.entry", TK_SLUS_ENTRY_PC,
                                             tk_ov_slus_entry, k_guard_slus_entry, 4, FO_CREDIT_SELF);
    const int r4 = func_override_add_guarded("tk.game.entry", TK_GAME_ENTRY_PC,
                                             tk_ov_game_entry, k_guard_game_entry, 4, FO_CREDIT_SELF);
    const int r5 = func_override_add_guarded("tk.game.overlay_memcpy", TK_GAME_MEMCPY_PC,
                                             tk_ov_game_memcpy, k_guard_game_memcpy, 4, FO_CREDIT_SELF);

    func_override_install();
    g_rt.overrides_installed =
        (r1 == FO_OK || r1 == FO_ERR_DUPLICATE) &&
        (r2 == FO_OK || r2 == FO_ERR_DUPLICATE) &&
        (r3 == FO_OK || r3 == FO_ERR_DUPLICATE) &&
        (r4 == FO_OK || r4 == FO_ERR_DUPLICATE) &&
        (r5 == FO_OK || r5 == FO_ERR_DUPLICATE);
    const bool ok = g_rt.overrides_installed;
    rt_unlock();
    return ok;
}

bool tk_runtime_hooks_init(void) {
    rt_lock();
    if (g_rt.initialized) {
        rt_unlock();
        return true;
    }
    memset(&g_rt, 0, sizeof(g_rt));
    if (!tk_image_registry_init(&g_rt.registry, TK_REVISION_US_19981013_UNCENSORED)) {
        rt_unlock();
        return false;
    }
    (void)tk_image_registry_set_overlay_base(&g_rt.registry, TK_OVERLAY_SLOT_VA);
    g_rt.initialized = true;
    if (!g_rt.atexit_registered) {
        g_rt.atexit_registered = (atexit(tk_atexit_export) == 0);
    }
    rt_unlock();

    tk_pc_save_init();
    tk_runtime_bind_pc_save_guest_io();
    return true;
}

void tk_runtime_hooks_reset(void) {
    rt_lock();
    if (!g_rt.initialized) {
        (void)tk_runtime_hooks_init();
        rt_unlock();
        return;
    }
    const bool overrides_were_installed = g_rt.overrides_installed;
    const bool atexit_was_registered = g_rt.atexit_registered;
    const bool codec_was_installed = g_rt.mc_stats.codec_installed;
    char saved_path[TK_MC_PATH_MAX];
    memcpy(saved_path, g_rt.shutdown_export_path, sizeof(saved_path));

    bool saved_bound[TK_MC_SLOT_COUNT];
    TkMemcardSlot *saved_slots = (TkMemcardSlot *)malloc(sizeof(g_rt.mc_slots));
    for (int s = 0; s < TK_MC_SLOT_COUNT; ++s) {
        saved_bound[s] = g_rt.mc_stats.slots_bound[s];
    }
    if (saved_slots) {
        memcpy(saved_slots, g_rt.mc_slots, sizeof(g_rt.mc_slots));
    }

    tk_image_registry_destroy(&g_rt.registry);
    memset(&g_rt, 0, sizeof(g_rt));
    (void)tk_image_registry_init(&g_rt.registry, TK_REVISION_US_19981013_UNCENSORED);
    (void)tk_image_registry_set_overlay_base(&g_rt.registry, TK_OVERLAY_SLOT_VA);
    g_rt.initialized = true;
    g_rt.overrides_installed = overrides_were_installed;
    g_rt.atexit_registered = atexit_was_registered;
    memcpy(g_rt.shutdown_export_path, saved_path, sizeof(saved_path));
    if (saved_slots) {
        for (int s = 0; s < TK_MC_SLOT_COUNT; ++s) {
            if (saved_bound[s]) {
                g_rt.mc_slots[s] = saved_slots[s];
                (void)tk_memcard_refresh_slot(&g_rt.mc_slots[s]);
                g_rt.mc_stats.slots_bound[s] = true;
                g_rt.mc_stats.slot_state[s] = g_rt.mc_slots[s].state;
            }
        }
        free(saved_slots);
    }
    if (codec_was_installed) {
        tk_runtime_hooks_memcard_install_codec();
    }
    rt_unlock();
}

/* A match went back over a change of programs: the registry follows quietly. The machine's own
 * marks are back already, so none are set here. */
static void tk_runtime_after_back(void) {
    rt_lock();
    const TkProgramId then = g_rt.active_resident;
    if (then == s_slot_holds) { rt_unlock(); return; }
    if (then == TK_IMG_NONE) {
        g_rt.active_resident = TK_IMG_NONE;
        s_slot_holds = TK_IMG_NONE;
        rt_unlock();
        return;
    }
    g_rt.active_resident = s_slot_holds;
    s_watching = true;
    (void)tk_runtime_hooks_on_exec_transition(then, 0u, 0u, 0u, 0u, NULL);
    s_watching = false;
    rt_unlock();
}

static void tk_runtime_on_session_reset(void) {
    s_slot_holds = TK_IMG_NONE;
    tk_runtime_hooks_reset();
    tk_pc_save_reset_session();
    /* Re-install memcard codec after reset_mod_owned_presentation() clears it,
     * so corrupt-card write protection stays active even when preloaded_mods=NONE. */
    tk_runtime_hooks_memcard_install_codec();
}

static void tk_runtime_on_activation(void) {
    if (!g_rt.initialized) {
        (void)tk_runtime_hooks_init();
    }
    (void)tk_runtime_hooks_install_overrides();
    tk_runtime_hooks_memcard_install_codec();
}

/* =========================================================================
 * Self-registering PSX_MOD_CONSTRUCTOR entry point
 * ========================================================================= */

PSX_MOD_CONSTRUCTOR(tk_runtime_hooks_register) {
    tk_timeline_add_bytes("resident program", &g_rt.active_resident, sizeof(g_rt.active_resident));
    tk_timeline_add_calls("resident program", tk_runtime_after_back, NULL);
    (void)tk_runtime_hooks_init();
    (void)tk_runtime_hooks_install_overrides();
    tk_runtime_hooks_memcard_install_codec();

    (void)psx_mod_register_session_reset_plugin(TK_PLUGIN_ID_RUNTIME_HOOKS,
                                                tk_runtime_on_session_reset);
    (void)psx_mod_register_activation_plugin(TK_PLUGIN_ID_RUNTIME_HOOKS,
                                             tk_runtime_on_activation);
    (void)psx_mod_register_vblank_plugin(TK_PLUGIN_ID_RUNTIME_HOOKS,
                                         tk_runtime_hooks_on_vblank);
    (void)psx_mod_register_savestate_plugin(TK_PLUGIN_ID_RUNTIME_HOOKS,
                                            tk_runtime_hooks_on_savestate_loaded);

    /* Guarded instruction observers at verified Exec & overlay loader PCs */
    (void)psx_mod_register_instruction_plugin(TK_PLUGIN_ID_RUNTIME_HOOKS,
                                              TK_SLUS_EXEC_CALLSITE_PC,
                                              k_insn_slus_exec_jal,
                                              tk_insn_on_slus_exec);
    (void)psx_mod_register_instruction_plugin(TK_PLUGIN_ID_RUNTIME_HOOKS,
                                              TK_GAME_RETURN_SEQ_PC,
                                              k_insn_game_ret_lw,
                                              tk_insn_on_game_return);
    (void)psx_mod_register_instruction_plugin(TK_PLUGIN_ID_RUNTIME_HOOKS,
                                              TK_GAME_EXEC_CALLSITE_PC,
                                              k_insn_game_exec_jal,
                                              tk_insn_on_game_return);
    (void)psx_mod_register_instruction_plugin(TK_PLUGIN_ID_RUNTIME_HOOKS,
                                              TK_OVL_PRACTICE_COPY_SETUP_PC,
                                              k_insn_practice_ovl_lui,
                                              tk_insn_on_practice_setup);
    (void)psx_mod_register_instruction_plugin(TK_PLUGIN_ID_RUNTIME_HOOKS,
                                              TK_OVL_KILL_COPY_SETUP_PC,
                                              k_insn_kill_ovl_lui,
                                              tk_insn_on_kill_setup);

    (void)psx_mod_register_command(TK_CMD_COVERAGE_EXPORT, tk_cmd_coverage_cb);
}
