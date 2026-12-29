/*
 * tk_fast_load.cpp — Thrill Kill (USA Full Uncensored / SLUS-00752)
 *                    Instant Resident Disc Loader & Progress-Bar VSync Collapse
 *
 * Replaces mechanical CD-ROM data reads in SLUS_007.52 (0x801AFB70) and
 * GAME.EXE (0x80013108) with verified in-memory resident-pack copies via
 * psx_mod_dma_write_ram(), and collapses redundant loading-bar VSync loops
 * (0x801ADE98 / 0x80063BB0) when the transfer already completed from memory.
 *
 * All 14 .STR FMV files are absent from the resident catalog and automatically
 * decline to the authentic MDEC/XA streaming path. CD-DA audio tracks are
 * untouched.
 */

#include "tk_fast_load.h"
#include "tk_fast_load_catalog.h"
#include "tk_match_profile.h"
#include "tk_pc_save.h"

#include "cpu_state.h"
#include "func_override.h"
#include "mod_plugins.h"

#if !defined(THRILL_KILL_TESTING)
#include "cdrom.h"
#include "mod_resident.h"
#include "psx_capture.h"
#include "psx_netplay.h"
#include "psx_title_match.h"
#endif

#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

/* ============================================================================
 * Verified 4-word residency guards for SLUS_007.52 and GAME.EXE
 * ============================================================================ */

/* SLUS_007.52 cd_start_read_by_id @ 0x801AFB70 */
constexpr uint32_t kGuardSlusStart[4] = {
    0x27BDFFE8u, 0x8F82029Cu, 0x00041880u, 0xAF850300u
};

/* GAME.EXE cd_start_read_by_id @ 0x80013108 */
constexpr uint32_t kGuardGameStart[4] = {
    0x27BDFFE8u, 0x8F820904u, 0x00041880u, 0xAF850AB4u
};

/* SLUS_007.52 wait_load_with_bar @ 0x801ADE98 */
constexpr uint32_t kGuardSlusWait[4] = {
    0x27BDFFE8u, 0x248407FFu, 0x000422C3u, 0xAFB00010u
};

/* GAME.EXE wait_load_with_bar @ 0x80063BB0 */
constexpr uint32_t kGuardGameWait[4] = {
    0x27BDFFE8u, 0x248407FFu, 0x000422C3u, 0xAFB00010u
};

/* GAME.EXE fighter mesh/anim table precompute @ 0x800418B4 (~72 frames pure CPU) */
constexpr uint32_t kGuardGamePrecompute[4] = {
    0x27BDFFE8u, 0xAFB00010u, 0x00008021u, 0xAFBF0014u
};

/* GAME.EXE arena/fighter TIM & mesh unpack @ 0x8006DB6C (~20 frames pure CPU across 5 calls) */
constexpr uint32_t kGuardGameUnpack[4] = {
    0x27BDFF28u, 0xAFB100B4u, 0x00C08821u, 0xAFBF00D4u
};

/* GAME.EXE PsyQ SsVabTransBody @ 0x8008A2BC (5x .VB uploads = ~25 VSyncs) */
constexpr uint32_t kGuardGameVabTrans[4] = {
    0x27BDFFD8u, 0xAFB3001Cu, 0x00809821u, 0x30A2FFFFu
};

/* SLUS_007.52 BIOS _bu_init trampoline (A0:0x70) @ 0x801C5EC4 (~147 frames) */
constexpr uint32_t kGuardSlusBuInit[4] = {
    0x240A00A0u, 0x01400008u, 0x24090070u, 0x00000000u
};

/* Verified PsyQ LIBSND/LIBSPU RAM globals inside GAME.EXE */
constexpr uint32_t kGameSvmVabUsedAddr    = 0x800DB230u; /* uint8_t[17] */
constexpr uint32_t kGameSvmVabStartAddr   = 0x800EE3A8u; /* uint32_t[17] SPU addr */
constexpr uint32_t kGameSvmVabTotalAddr   = 0x800EC9F0u; /* uint32_t[17] byte size */
constexpr uint32_t kGameSpuTransModeAddr  = 0x8009E59Cu; /* _spu_transMode */
constexpr uint32_t kGameSpuTsaAddr        = 0x8009EA24u; /* uint16_t _spu_tsa */
constexpr uint32_t kGameSpuTransFlagAddr  = 0x8009EA28u; /* _spu_trans_mode */
constexpr uint32_t kGameSpuInTransferAddr = 0x8009EA40u; /* _spu_inTransfer (1=done) */
constexpr uint32_t kGameSpuMaxWriteBytes  = 0x0007EFF0u;

/* Verified $gp-relative global offsets */
struct LoaderGpLayout {
    uint32_t size_tbl_off;
    uint32_t loc_tbl_off;
    uint32_t cd_dst_off;
    uint32_t cd_state_off;
    uint32_t cd_sectors_off;
    uint32_t cd_size_off;
    uint32_t cur_file_sectors_off;
    uint32_t cur_file_rem_off;
    uint32_t total_loaded_off;
    uint32_t expected_total_off;
};

constexpr LoaderGpLayout kSlusLayout = {
    0x029Cu, /* g_size_tbl */
    0x023Cu, /* g_loc_tbl */
    0x0300u, /* g_cd_dst */
    0x0290u, /* g_cd_state */
    0x0234u, /* g_cd_sectors */
    0x0264u, /* g_cd_size */
    0x0214u, /* g_cur_file_sectors */
    0x0210u, /* g_cur_file_rem */
    0x0188u, /* g_total_loaded_sectors */
    0x0184u, /* g_expected_total_sectors */
};

constexpr LoaderGpLayout kGameLayout = {
    0x0904u, /* g_size_tbl */
    0x070Cu, /* g_loc_tbl */
    0x0AB4u, /* g_cd_dst */
    0x08ECu, /* g_cd_state */
    0x0584u, /* g_cd_sectors */
    0x07BCu, /* g_cd_size */
    0x0660u, /* g_cur_file_sectors */
    0x065Cu, /* g_cur_file_rem */
    0x045Cu, /* g_total_loaded_sectors */
    0x0458u, /* g_expected_total_sectors */
};

struct FastLoadState {
    std::atomic<bool>     initialized{false};
    std::atomic<bool>     overrides_installed{false};
    std::atomic<bool>     enabled{true};
    std::atomic<bool>     faithful_mode{false};
    std::atomic<bool>     cd_speed_accelerated{false};
    std::atomic<bool>     pack_ready{false};
    std::atomic<uint32_t> pack_file_count{0u};
    double                prepare_ms = 0.0;

    std::atomic<uint64_t> slus_served{0u};
    std::atomic<uint64_t> game_served{0u};
    std::atomic<uint64_t> slus_declined{0u};
    std::atomic<uint64_t> game_declined{0u};
    std::atomic<uint64_t> slus_wait_skipped{0u};
    std::atomic<uint64_t> game_wait_skipped{0u};
    std::atomic<uint64_t> game_precompute_uncharged{0u};
    std::atomic<uint64_t> game_unpack_uncharged{0u};
    std::atomic<uint64_t> game_vab_instant{0u};
    std::atomic<uint64_t> slus_bu_init_skipped{0u};
    std::atomic<uint64_t> bytes_served{0u};
    std::atomic<uint64_t> spu_bytes_uploaded{0u};
    bool                  bu_init_completed_once = false;

#if !defined(THRILL_KILL_TESTING)
    const PSXResidentPack *pack = nullptr;
    bool                   pack_attempted = false;
#endif

    bool              has_test_ops = false;
    TkFastLoadHostOps test_ops{};
};

FastLoadState &fl_state() {
    static FastLoadState s;
    return s;
}

bool iequals_ascii(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (std::tolower(static_cast<unsigned char>(*a++)) !=
            std::tolower(static_cast<unsigned char>(*b++))) {
            return false;
        }
    }
    return *a == '\0' && *b == '\0';
}

/* Returns -1 if unset/invalid, 0 if forced off, 1 if forced on. */
int env_fast_load_override() {
    const char *v = std::getenv("TK_FAST_LOAD");
    if (!v || !v[0]) return -1;
    if (std::strcmp(v, "0") == 0 || iequals_ascii(v, "false") ||
        iequals_ascii(v, "off") || iequals_ascii(v, "no")) {
        return 0;
    }
    if (std::strcmp(v, "1") == 0 || iequals_ascii(v, "true") ||
        iequals_ascii(v, "on") || iequals_ascii(v, "yes")) {
        return 1;
    }
    return -1;
}

/* ---- Host ABI Dispatch (real psxrecomp vs synthetic test injection) ---- */

uint8_t host_read_byte(uint32_t addr) {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops && s.test_ops.read_byte) {
        return s.test_ops.read_byte(addr);
    }
#if !defined(THRILL_KILL_TESTING)
    return psx_mod_read_byte(addr);
#else
    (void)addr;
    return 0u;
#endif
}

void host_write_byte(uint32_t addr, uint8_t val) {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops && s.test_ops.write_byte) {
        s.test_ops.write_byte(addr, val);
        return;
    }
#if !defined(THRILL_KILL_TESTING)
    psx_mod_write_byte(addr, val);
#else
    (void)addr;
    (void)val;
#endif
}

void host_write_half(uint32_t addr, uint16_t val) {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops && s.test_ops.write_half) {
        s.test_ops.write_half(addr, val);
        return;
    }
#if !defined(THRILL_KILL_TESTING)
    psx_mod_write_half(addr, val);
#else
    (void)addr;
    (void)val;
#endif
}

uint32_t host_read_word(uint32_t addr) {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops && s.test_ops.read_word) {
        return s.test_ops.read_word(addr);
    }
#if !defined(THRILL_KILL_TESTING)
    return psx_mod_read_word(addr);
#else
    (void)addr;
    return 0u;
#endif
}

void host_write_word(uint32_t addr, uint32_t val) {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops && s.test_ops.write_word) {
        s.test_ops.write_word(addr, val);
        return;
    }
#if !defined(THRILL_KILL_TESTING)
    psx_mod_write_word(addr, val);
#else
    (void)addr;
    (void)val;
#endif
}

int host_dma_write_ram(uint32_t addr, const void *data, uint32_t bytes, int lba) {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops && s.test_ops.dma_write_ram) {
        return s.test_ops.dma_write_ram(addr, data, bytes, lba);
    }
#if !defined(THRILL_KILL_TESTING)
    return psx_mod_dma_write_ram(addr, data, bytes, lba);
#else
    (void)addr;
    (void)data;
    (void)bytes;
    (void)lba;
    return 0;
#endif
}

int host_spu_upload(uint32_t spu_addr, uint32_t guest_src, uint32_t bytes, int stop_after) {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops && s.test_ops.spu_upload) {
        return s.test_ops.spu_upload(spu_addr, guest_src, bytes, stop_after);
    }
#if !defined(THRILL_KILL_TESTING)
    return psx_mod_spu_upload(spu_addr, guest_src, bytes, stop_after);
#else
    (void)spu_addr;
    (void)guest_src;
    (void)bytes;
    (void)stop_after;
    return 0;
#endif
}

uint32_t host_call_guest_uncharged(CPUState *cpu, uint32_t fn, uint32_t ra,
                                   uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                   uint32_t budget_cycles, int *charged) {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops && s.test_ops.call_guest_uncharged) {
        return s.test_ops.call_guest_uncharged(cpu, fn, ra, a0, a1, a2, a3, budget_cycles, charged);
    }
#if !defined(THRILL_KILL_TESTING)
    return psx_mod_call_guest_uncharged(cpu, fn, ra, a0, a1, a2, a3, budget_cycles, charged);
#else
    (void)cpu; (void)fn; (void)ra; (void)a0; (void)a1; (void)a2; (void)a3; (void)budget_cycles;
    if (charged) *charged = 0;
    return 0u;
#endif
}

bool host_pc_save_enabled() {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops && s.test_ops.pc_save_enabled) {
        return s.test_ops.pc_save_enabled() != 0;
    }
    return tk_pc_save_is_enabled();
}

void host_record_event(const char *op, uint32_t file_idx, uint32_t lba, uint32_t bytes, int served) {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops) {
        if (s.test_ops.record_event) {
            s.test_ops.record_event(op, file_idx, lba, bytes, served);
        }
        return;
    }
#if !defined(THRILL_KILL_TESTING)
    psx_resident_record(op, file_idx, lba, bytes, served);
#else
    (void)op;
    (void)file_idx;
    (void)lba;
    (void)bytes;
    (void)served;
#endif
}

bool host_capture_requested() {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops) {
        return s.test_ops.capture_requested ? (s.test_ops.capture_requested() != 0) : false;
    }
#if !defined(THRILL_KILL_TESTING)
    return psx_capture_requested() != 0;
#else
    return false;
#endif
}

bool host_netplay_active() {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops) {
        return s.test_ops.netplay_active ? (s.test_ops.netplay_active() != 0) : false;
    }
#if !defined(THRILL_KILL_TESTING)
    return tk_match_active();
#else
    return false;
#endif
}

bool host_game_started() {
    const FastLoadState &s = fl_state();
    if (s.has_test_ops) {
        return s.test_ops.game_started ? (s.test_ops.game_started() != 0) : true;
    }
#if !defined(THRILL_KILL_TESTING)
    return psx_mod_game_started() != 0;
#else
    return false;
#endif
}

void host_apply_disc_speed(bool accelerate, bool restored = false) {
    FastLoadState &s = fl_state();
    /* A savestate replaces the controller's speed but not our local flag. */
    if (!accelerate && !restored && !s.cd_speed_accelerated.load(std::memory_order_relaxed)) return;
    const bool started = host_game_started();
    if (accelerate && !started) return; /* Keep BIOS boot at authentic 1x. */
    if (s.has_test_ops) {
        if (!s.test_ops.set_disc_speed) return;
        s.test_ops.set_disc_speed(accelerate ? 0 : 1, accelerate ? 256 : 0);
    }
#if !defined(THRILL_KILL_TESTING)
    else {
        cdrom_set_game_speed(accelerate ? 0 : 1);
        if (started || restored) cdrom_set_speed(accelerate ? 0 : 1);
        if (accelerate) cdrom_set_instant_rate(256);
    }
#endif
    s.cd_speed_accelerated.store(accelerate, std::memory_order_relaxed);
}

/* The drive's speed belongs to the machine's state. In a match it is the same number on every PC
 * from the first hook on, whatever this player has set, and it is only written at a fixed place of
 * the game's program: a tick that is played again finds it again. */
constexpr int kMatchDiscSpeed = 4, kMatchInstantRate = 32;

void pin_match_disc_speed() {
    FastLoadState &s = fl_state();
    if (s.has_test_ops) {
        if (s.test_ops.set_disc_speed) s.test_ops.set_disc_speed(kMatchDiscSpeed, kMatchInstantRate);
    }
#if !defined(THRILL_KILL_TESTING)
    else {
        cdrom_set_game_speed(kMatchDiscSpeed);
        cdrom_set_speed(kMatchDiscSpeed);
        cdrom_set_instant_rate(kMatchInstantRate);
    }
#endif
    /* After the match the player's own speed comes back. */
    s.cd_speed_accelerated.store(true, std::memory_order_relaxed);
}

/* In a match always, on every PC: nobody starts one without the complete pack. */
bool is_effective_now() {
    const FastLoadState &s = fl_state();
    if (host_netplay_active()) {
        return true;
    }
    const int env_ov = env_fast_load_override();
    if (env_ov == 0) {
        return false;
    }
    if (env_ov == 1) {
        return true;
    }
    if (host_capture_requested()) {
        return false;
    }
    return s.enabled.load(std::memory_order_relaxed) &&
           !s.faithful_mode.load(std::memory_order_relaxed);
}

void sync_disc_speed_now(bool restored = false) {
    if (host_netplay_active()) return;      /* pinned by the hooks */
    host_apply_disc_speed(is_effective_now(), restored);
}

const uint8_t *lookup_resident_lba(uint32_t lba, uint32_t padded_bytes, uint32_t *out_file_idx) {
    FastLoadState &s = fl_state();
    if (s.has_test_ops) {
        if (s.test_ops.find_lba) {
            return s.test_ops.find_lba(lba, padded_bytes, out_file_idx);
        }
        return nullptr;
    }
#if !defined(THRILL_KILL_TESTING)
    if (!s.pack && !s.pack_attempted) {
        /* Prepare all 379 non-STR files (~19.6 MiB) in one shared ISO read
         * session (or verified disk cache when available). */
        s.pack_attempted = true;
        static PSXResidentFile s_files[TK_FAST_LOAD_CATALOG_COUNT];
        for (uint32_t i = 0u; i < TK_FAST_LOAD_CATALOG_COUNT; ++i) {
            s_files[i].path = k_tk_fast_load_paths[i];
            s_files[i].stock_size = 0u;
            s_files[i].stock_sha256 = nullptr;
        }
        PSXResidentSpec spec{};
        spec.struct_size = sizeof(spec);
        spec.title = "ThrillKill";
        spec.format = "tk-non-str-v1";
        spec.files = s_files;
        spec.file_count = TK_FAST_LOAD_CATALOG_COUNT;
        spec.policy = PSX_RESIDENT_ALLOW_MODIFIED;
        spec.max_file_bytes = 4u * 1024u * 1024u;
        spec.derive = nullptr;
        spec.derive_user = nullptr;
        spec.keep_packs = 2u;

        const auto t0 = std::chrono::steady_clock::now();
        s.pack = psx_resident_prepare(&spec);
        const auto t1 = std::chrono::steady_clock::now();
        s.prepare_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        if (s.pack) {
            const uint32_t n = psx_resident_file_count(s.pack);
            s.pack_file_count.store(n, std::memory_order_relaxed);
            s.pack_ready.store(true, std::memory_order_relaxed);
            std::fprintf(stdout,
                         "tk_fast_load: prepared %u resident non-STR files in %.1f ms\n",
                         (unsigned)n, s.prepare_ms);
        } else {
            s.pack_file_count.store(0u, std::memory_order_relaxed);
            s.pack_ready.store(false, std::memory_order_relaxed);
            /* If we ran before disc mount, allow retry once game starts. */
            if (!host_game_started()) {
                s.pack_attempted = false;
            }
        }
    }
    if (!s.pack) {
        return nullptr;
    }
    return psx_resident_find_lba(s.pack, lba, padded_bytes, out_file_idx);
#else
    (void)lba;
    (void)padded_bytes;
    (void)out_file_idx;
    return nullptr;
#endif
}

bool pack_complete() {
    FastLoadState &s = fl_state();
    if (s.has_test_ops) return s.test_ops.find_lba != nullptr;
#if !defined(THRILL_KILL_TESTING)
    if (!s.pack) (void)lookup_resident_lba(0u, 2048u, nullptr);
    return s.pack && s.pack_file_count.load(std::memory_order_relaxed) == TK_FAST_LOAD_CATALOG_COUNT;
#else
    return false;
#endif
}

void leave_match() {
#if !defined(THRILL_KILL_TESTING)
    psx_title_match_leave();
#endif
}

/* Decode packed PsyQ CdlLOC word (byte0=min, byte1=sec, byte2=sector, BCD). */
bool decode_cdloc_lba(uint32_t loc_word, uint32_t *out_lba) {
    const uint32_t m_bcd = loc_word & 0xFFu;
    const uint32_t s_bcd = (loc_word >> 8) & 0xFFu;
    const uint32_t f_bcd = (loc_word >> 16) & 0xFFu;

    const uint32_t m_hi = m_bcd >> 4, m_lo = m_bcd & 0x0Fu;
    const uint32_t s_hi = s_bcd >> 4, s_lo = s_bcd & 0x0Fu;
    const uint32_t f_hi = f_bcd >> 4, f_lo = f_bcd & 0x0Fu;
    if (m_hi > 9u || m_lo > 9u || s_hi > 9u || s_lo > 9u || f_hi > 9u || f_lo > 9u) {
        return false;
    }

    const uint32_t minute = m_hi * 10u + m_lo;
    const uint32_t second = s_hi * 10u + s_lo;
    const uint32_t sector = f_hi * 10u + f_lo;
    if (second >= 60u || sector >= 75u) {
        return false;
    }
    const uint32_t abs_sector = (minute * 60u + second) * 75u + sector;
    if (abs_sector < 150u) {
        return false;
    }
    *out_lba = abs_sector - 150u;
    return true;
}

bool is_valid_ram_ptr(uint32_t addr) {
    const uint32_t seg = addr & 0xE0000000u;
    if (seg != 0x80000000u && seg != 0xA0000000u && seg != 0x00000000u) {
        return false;
    }
    return (addr & 0x1FFFFFFFu) < 0x00200000u;
}

int handle_cd_start_read_by_id(CPUState *cpu,
                               const LoaderGpLayout &lay,
                               const char *op_name,
                               bool is_slus) {
    if (!cpu) return 0;
    FastLoadState &s = fl_state();

    if (!is_effective_now()) {
        sync_disc_speed_now();
        return 0;
    }

    const bool match = host_netplay_active();
    if (match) {
        pin_match_disc_speed();
        /* The room has asked for the pack before the start. Without it this PC would read from the
         * disc and leave the others' time: it goes, it does not play on by itself. */
        if (!pack_complete()) {
            leave_match();
            return 0;
        }
    }
    sync_disc_speed_now();

    const uint32_t fid = cpu->gpr[4];
    const uint32_t dst_buf = cpu->gpr[5];
    const uint32_t gp = cpu->gpr[28];

    auto note_decline = [&](uint32_t lba, uint32_t bytes) -> int {
        if (is_slus) {
            s.slus_declined.fetch_add(1u, std::memory_order_relaxed);
        } else {
            s.game_declined.fetch_add(1u, std::memory_order_relaxed);
        }
        host_record_event(op_name, UINT32_MAX, lba, bytes, 0);
        return 0;
    };

    if (fid >= TK_FL_MAX_FILE_ID || (dst_buf & 3u) != 0u || !is_valid_ram_ptr(dst_buf) ||
        !is_valid_ram_ptr(gp)) {
        return note_decline(0u, 0u);
    }

    const uint32_t size_tbl = host_read_word(gp + lay.size_tbl_off);
    const uint32_t loc_tbl  = host_read_word(gp + lay.loc_tbl_off);
    if (!is_valid_ram_ptr(size_tbl) || !is_valid_ram_ptr(loc_tbl)) {
        return note_decline(0u, 0u);
    }

    const uint32_t file_size = host_read_word(size_tbl + fid * 4u);
    const uint32_t loc_word  = host_read_word(loc_tbl + fid * 4u);
    uint32_t lba = 0u;
    if (file_size == 0u || file_size > 0x00200000u || !decode_cdloc_lba(loc_word, &lba)) {
        return note_decline(0u, file_size);
    }

    const uint32_t sectors = (file_size + 2047u) >> 11;
    const uint32_t padded_bytes = sectors << 11;
    uint32_t file_idx = UINT32_MAX;
    const uint8_t *data = lookup_resident_lba(lba, padded_bytes, &file_idx);
    if (!data) {
        return note_decline(lba, padded_bytes);
    }

    if (!host_dma_write_ram(dst_buf, data, padded_bytes, static_cast<int>(lba))) {
        return note_decline(lba, padded_bytes);
    }

    /* Publish exact guest loader state with g_cd_state = 0 (already complete),
     * matching the game's built-in synchronous devkit completion contract. */
    host_write_word(gp + lay.cd_dst_off, dst_buf);
    host_write_word(gp + lay.cd_sectors_off, sectors);
    host_write_word(gp + lay.cd_size_off, file_size);
    host_write_word(gp + lay.cd_state_off, 0u);

    cpu->gpr[2] = padded_bytes;

    if (is_slus) {
        s.slus_served.fetch_add(1u, std::memory_order_relaxed);
    } else {
        s.game_served.fetch_add(1u, std::memory_order_relaxed);
    }
    s.bytes_served.fetch_add(padded_bytes, std::memory_order_relaxed);
    host_record_event(op_name, file_idx, lba, padded_bytes, 1);
    psx_mod_counter_add("tk_fastload.served", 1u);
    return 1;
}

int handle_wait_load_with_bar(CPUState *cpu,
                              const LoaderGpLayout &lay,
                              bool is_slus) {
    if (!cpu) return 0;
    if (!is_effective_now()) {
        return 0;
    }

    const uint32_t gp = cpu->gpr[28];
    if (!is_valid_ram_ptr(gp)) {
        return 0;
    }

    /* Only collapse the progress-bar VSync loop when no CD transfer is pending. */
    if (host_read_word(gp + lay.cd_state_off) != 0u) {
        return 0;
    }

    const int32_t padded_bytes = static_cast<int32_t>(cpu->gpr[4]);
    const int32_t sectors = (padded_bytes + 2047) >> 11;
    const int32_t prev_total = static_cast<int32_t>(host_read_word(gp + lay.total_loaded_off));
    const int32_t max_total  = static_cast<int32_t>(host_read_word(gp + lay.expected_total_off));
    int32_t next_total = prev_total + sectors;
    if (next_total > max_total) {
        next_total = max_total;
    }

    host_write_word(gp + lay.cur_file_sectors_off, static_cast<uint32_t>(sectors));
    host_write_word(gp + lay.cur_file_rem_off, 0u);
    host_write_word(gp + lay.total_loaded_off, static_cast<uint32_t>(next_total));

    cpu->gpr[2] = 1u;

    FastLoadState &s = fl_state();
    if (is_slus) {
        s.slus_wait_skipped.fetch_add(1u, std::memory_order_relaxed);
    } else {
        s.game_wait_skipped.fetch_add(1u, std::memory_order_relaxed);
    }
    return 1;
}

/* ---- Registered Guarded Override Callbacks ---- */

int tk_ov_slus_cd_start(CPUState *cpu) {
    return handle_cd_start_read_by_id(cpu, kSlusLayout, "tk_fastload.slus_read", true);
}

int tk_ov_game_cd_start(CPUState *cpu) {
    return handle_cd_start_read_by_id(cpu, kGameLayout, "tk_fastload.game_read", false);
}

int tk_ov_slus_wait_bar(CPUState *cpu) {
    return handle_wait_load_with_bar(cpu, kSlusLayout, true);
}

int tk_ov_game_wait_bar(CPUState *cpu) {
    return handle_wait_load_with_bar(cpu, kGameLayout, false);
}

/* GAME.EXE 0x800418B4: pure CPU/RAM fighter mesh & animation-table precompute
 * (~72 PS1 frames = 1.20s at 33.87 MHz). Execute identically in zero guest time
 * via psx_mod_call_guest_uncharged (~2 ms on host). */
thread_local bool g_in_uncharged_precompute = false;

int tk_ov_game_precompute(CPUState *cpu) {
    if (!cpu || g_in_uncharged_precompute || !is_effective_now()) {
        return 0;
    }
    g_in_uncharged_precompute = true;
    int charged = 0;
    const uint32_t v0 = host_call_guest_uncharged(
        cpu, TK_FL_GAME_PRECOMPUTE_ADDR, cpu->gpr[31],
        cpu->gpr[4], cpu->gpr[5], cpu->gpr[6], cpu->gpr[7],
        0u, &charged);
    g_in_uncharged_precompute = false;
    cpu->gpr[2] = v0;
    fl_state().game_precompute_uncharged.fetch_add(1u, std::memory_order_relaxed);
    psx_mod_counter_add("tk_fastload.precompute_uncharged", 1u);
    return 1;
}

/* GAME.EXE 0x8006DB6C: pure CPU/RAM (+scratchpad) arena/fighter TIM & mesh
 * unpacking (5 calls per match load = ~20 PS1 frames). Execute identically in
 * zero guest time via psx_mod_call_guest_uncharged. */
thread_local bool g_in_uncharged_unpack = false;

int tk_ov_game_unpack(CPUState *cpu) {
    if (!cpu || g_in_uncharged_unpack || !is_effective_now()) {
        return 0;
    }
    g_in_uncharged_unpack = true;
    int charged = 0;
    const uint32_t v0 = host_call_guest_uncharged(
        cpu, TK_FL_GAME_UNPACK_ADDR, cpu->gpr[31],
        cpu->gpr[4], cpu->gpr[5], cpu->gpr[6], cpu->gpr[7],
        0u, &charged);
    g_in_uncharged_unpack = false;
    cpu->gpr[2] = v0;
    fl_state().game_unpack_uncharged.fetch_add(1u, std::memory_order_relaxed);
    psx_mod_counter_add("tk_fastload.unpack_uncharged", 1u);
    return 1;
}

/* GAME.EXE 0x8008A2BC: PsyQ SsVabTransBody(a0 = vb_buf, a1 = vab_id).
 * Synchronously uploads VAB ADPCM body via psx_mod_spu_upload() and publishes
 * PsyQ completed state (_spu_inTransfer = 1) so SsVabTransCompleted returns 1
 * immediately with zero VSync stalls (~25 frames saved per match load). */
int tk_ov_game_vab_trans(CPUState *cpu) {
    if (!cpu || !is_effective_now()) {
        return 0;
    }
    const uint32_t vb_buf = cpu->gpr[4];
    const uint32_t vab_u16 = cpu->gpr[5] & 0xFFFFu;
    if (vab_u16 >= 17u || (vb_buf & 3u) != 0u || !is_valid_ram_ptr(vb_buf)) {
        return 0;
    }
    const int16_t vab_id = static_cast<int16_t>(vab_u16);
    if (vab_id < 0 || host_read_byte(kGameSvmVabUsedAddr + static_cast<uint32_t>(vab_id)) != 2u) {
        return 0;
    }

    const uint32_t spu_addr = host_read_word(kGameSvmVabStartAddr + static_cast<uint32_t>(vab_id) * 4u);
    uint32_t vab_size = host_read_word(kGameSvmVabTotalAddr + static_cast<uint32_t>(vab_id) * 4u);
    if (vab_size > kGameSpuMaxWriteBytes) {
        vab_size = kGameSpuMaxWriteBytes;
    }
    if (vab_size == 0u || (vab_size & 3u) != 0u || (spu_addr & 7u) != 0u) {
        return 0;
    }

    if (!host_spu_upload(spu_addr, vb_buf, vab_size, 1)) {
        return 0;
    }

    /* Mirror exact PsyQ SpuSetTransferMode(0) + SpuSetTransferStartAddr +
     * completed DMA4 state + _svm_vab_used[vab_id] = 1. */
    host_write_word(kGameSpuTransModeAddr, 0u);
    host_write_word(kGameSpuTransFlagAddr, 0u);
    host_write_half(kGameSpuTsaAddr, static_cast<uint16_t>(spu_addr >> 3));
    host_write_word(kGameSpuInTransferAddr, 1u);
    host_write_byte(kGameSvmVabUsedAddr + static_cast<uint32_t>(vab_id), 1u);

    cpu->gpr[2] = static_cast<uint32_t>(static_cast<int32_t>(vab_id));
    FastLoadState &s = fl_state();
    s.game_vab_instant.fetch_add(1u, std::memory_order_relaxed);
    s.spu_bytes_uploaded.fetch_add(vab_size, std::memory_order_relaxed);
    psx_mod_counter_add("tk_fastload.vab_instant", 1u);
    return 1;
}

/* SLUS_007.52 0x801C5EC4: BIOS _bu_init() (A0:0x70), which spends ~147 frames
 * (2.45s) probing both memory card slots on boot AND on every return from
 * GAME.EXE -> SLUS_007.52. Skip in a match, when Native PC Saves own persistence, or when
 * _bu_init already ran once this session in legacy memory-card mode. */
int tk_ov_slus_bu_init(CPUState *cpu) {
    if (!cpu || !is_effective_now()) {
        return 0;
    }
    FastLoadState &s = fl_state();
    if (host_netplay_active() || host_pc_save_enabled() || s.bu_init_completed_once) {
        s.slus_bu_init_skipped.fetch_add(1u, std::memory_order_relaxed);
        psx_mod_counter_add("tk_fastload.bu_init_skipped", 1u);
        return 1;
    }
    /* Legacy memcard mode: let _bu_init run once on cold boot; skip on returns. */
    s.bu_init_completed_once = true;
    return 0;
}

int tk_fast_load_status_cmd(const char *args, char *reply, int cap) {
    (void)args;
    if (!reply || cap <= 0) return -1;
    (void)tk_fast_load_format_status_json(reply, static_cast<size_t>(cap), nullptr);
    reply[cap - 1] = '\0';
    return 0;
}

}  // namespace

extern "C" {

bool tk_fast_load_init(void) {
    FastLoadState &s = fl_state();
    s.initialized.store(true, std::memory_order_relaxed);
    return true;
}

bool tk_fast_load_install_overrides(void) {
    FastLoadState &s = fl_state();
    if (!s.initialized.load(std::memory_order_relaxed)) {
        (void)tk_fast_load_init();
    }
    if (s.overrides_installed.load(std::memory_order_relaxed)) {
        return true;
    }

    auto add_ok = [](int r) { return r == FO_OK || r == FO_ERR_DUPLICATE; };
    bool ok = true;
    ok &= add_ok(func_override_add_guarded("tk.fastload.slus_start",
                                           TK_FL_SLUS_CD_START_ADDR,
                                           tk_ov_slus_cd_start,
                                           kGuardSlusStart, 4, 0));
    ok &= add_ok(func_override_add_guarded("tk.fastload.game_start",
                                           TK_FL_GAME_CD_START_ADDR,
                                           tk_ov_game_cd_start,
                                           kGuardGameStart, 4, 0));
    ok &= add_ok(func_override_add_guarded("tk.fastload.slus_wait",
                                           TK_FL_SLUS_WAIT_BAR_ADDR,
                                           tk_ov_slus_wait_bar,
                                           kGuardSlusWait, 4, 0));
    ok &= add_ok(func_override_add_guarded("tk.fastload.game_wait",
                                           TK_FL_GAME_WAIT_BAR_ADDR,
                                           tk_ov_game_wait_bar,
                                           kGuardGameWait, 4, 0));
    ok &= add_ok(func_override_add_guarded("tk.fastload.game_precompute",
                                           TK_FL_GAME_PRECOMPUTE_ADDR,
                                           tk_ov_game_precompute,
                                           kGuardGamePrecompute, 4, FO_CREDIT_SELF));
    ok &= add_ok(func_override_add_guarded("tk.fastload.game_unpack",
                                           TK_FL_GAME_UNPACK_ADDR,
                                           tk_ov_game_unpack,
                                           kGuardGameUnpack, 4, FO_CREDIT_SELF));
    ok &= add_ok(func_override_add_guarded("tk.fastload.game_vab_trans",
                                           TK_FL_GAME_VAB_TRANS_ADDR,
                                           tk_ov_game_vab_trans,
                                           kGuardGameVabTrans, 4, 0));
    ok &= add_ok(func_override_add_guarded("tk.fastload.slus_bu_init",
                                           TK_FL_SLUS_BU_INIT_ADDR,
                                           tk_ov_slus_bu_init,
                                           kGuardSlusBuInit, 4, 0));
    func_override_install();

    s.overrides_installed.store(ok, std::memory_order_relaxed);
    return ok;
}

void tk_fast_load_on_activate(void) {
    (void)tk_fast_load_init();
    (void)tk_fast_load_install_overrides();
    sync_disc_speed_now();
}

void tk_fast_load_on_session_reset(void) {
    FastLoadState &s = fl_state();
#if !defined(THRILL_KILL_TESTING)
    s.pack = nullptr;
    s.pack_attempted = false;
#endif
    s.pack_ready.store(false, std::memory_order_relaxed);
    s.pack_file_count.store(0u, std::memory_order_relaxed);
    s.prepare_ms = 0.0;
    s.slus_served.store(0u, std::memory_order_relaxed);
    s.game_served.store(0u, std::memory_order_relaxed);
    s.slus_declined.store(0u, std::memory_order_relaxed);
    s.game_declined.store(0u, std::memory_order_relaxed);
    s.slus_wait_skipped.store(0u, std::memory_order_relaxed);
    s.game_wait_skipped.store(0u, std::memory_order_relaxed);
    s.game_precompute_uncharged.store(0u, std::memory_order_relaxed);
    s.game_unpack_uncharged.store(0u, std::memory_order_relaxed);
    s.game_vab_instant.store(0u, std::memory_order_relaxed);
    s.slus_bu_init_skipped.store(0u, std::memory_order_relaxed);
    s.bytes_served.store(0u, std::memory_order_relaxed);
    s.spu_bytes_uploaded.store(0u, std::memory_order_relaxed);
    s.bu_init_completed_once = false;
    if (host_netplay_active()) pin_match_disc_speed();
    else host_apply_disc_speed(false);
}

bool tk_fast_load_pack_complete(void) {
    return pack_complete();
}

void tk_fast_load_pin_match_disc_speed(void) {
    if (host_netplay_active()) pin_match_disc_speed();
}

void tk_fast_load_on_vblank(void) {
    sync_disc_speed_now();
}

void tk_fast_load_on_savestate_loaded(void) {
    sync_disc_speed_now(true);
}

void tk_fast_load_set_enabled(bool enabled) {
    fl_state().enabled.store(enabled, std::memory_order_relaxed);
    sync_disc_speed_now();
}

void tk_fast_load_set_faithful_mode(bool faithful) {
    fl_state().faithful_mode.store(faithful, std::memory_order_relaxed);
    sync_disc_speed_now();
}

bool tk_fast_load_is_effective(void) {
    return is_effective_now();
}

void tk_fast_load_get_stats(TkFastLoadStats *out_stats) {
    if (!out_stats) return;
    const FastLoadState &s = fl_state();
    std::memset(out_stats, 0, sizeof(*out_stats));
    out_stats->initialized          = s.initialized.load(std::memory_order_relaxed);
    out_stats->overrides_installed  = s.overrides_installed.load(std::memory_order_relaxed);
    out_stats->enabled              = s.enabled.load(std::memory_order_relaxed);
    out_stats->faithful_mode        = s.faithful_mode.load(std::memory_order_relaxed);
    out_stats->effective            = is_effective_now();
    out_stats->pack_ready           = s.pack_ready.load(std::memory_order_relaxed);
    out_stats->cd_speed_accelerated = s.cd_speed_accelerated.load(std::memory_order_relaxed);
    out_stats->pack_file_count      = s.pack_file_count.load(std::memory_order_relaxed);
    out_stats->prepare_ms           = s.prepare_ms;
    out_stats->slus_served          = s.slus_served.load(std::memory_order_relaxed);
    out_stats->game_served          = s.game_served.load(std::memory_order_relaxed);
    out_stats->slus_declined        = s.slus_declined.load(std::memory_order_relaxed);
    out_stats->game_declined        = s.game_declined.load(std::memory_order_relaxed);
    out_stats->slus_wait_skipped    = s.slus_wait_skipped.load(std::memory_order_relaxed);
    out_stats->game_wait_skipped    = s.game_wait_skipped.load(std::memory_order_relaxed);
    out_stats->game_precompute_uncharged = s.game_precompute_uncharged.load(std::memory_order_relaxed);
    out_stats->game_unpack_uncharged     = s.game_unpack_uncharged.load(std::memory_order_relaxed);
    out_stats->game_vab_instant          = s.game_vab_instant.load(std::memory_order_relaxed);
    out_stats->slus_bu_init_skipped = s.slus_bu_init_skipped.load(std::memory_order_relaxed);
    out_stats->bytes_served         = s.bytes_served.load(std::memory_order_relaxed);
    out_stats->spu_bytes_uploaded   = s.spu_bytes_uploaded.load(std::memory_order_relaxed);
}

bool tk_fast_load_format_status_json(char *buf, size_t buf_cap, size_t *out_len) {
    TkFastLoadStats st{};
    tk_fast_load_get_stats(&st);
    const int n = std::snprintf(
        buf, buf_cap,
        "{"
        "\"initialized\":%s,"
        "\"overrides_installed\":%s,"
        "\"enabled\":%s,"
        "\"faithful_mode\":%s,"
        "\"effective\":%s,"
        "\"pack_ready\":%s,"
        "\"cd_speed_accelerated\":%s,"
        "\"pack_file_count\":%u,"
        "\"prepare_ms\":%.2f,"
        "\"slus_served\":%llu,"
        "\"game_served\":%llu,"
        "\"slus_declined\":%llu,"
        "\"game_declined\":%llu,"
        "\"slus_wait_skipped\":%llu,"
        "\"game_wait_skipped\":%llu,"
        "\"game_precompute_uncharged\":%llu,"
        "\"game_unpack_uncharged\":%llu,"
        "\"game_vab_instant\":%llu,"
        "\"slus_bu_init_skipped\":%llu,"
        "\"bytes_served\":%llu,"
        "\"spu_bytes_uploaded\":%llu"
        "}",
        st.initialized ? "true" : "false",
        st.overrides_installed ? "true" : "false",
        st.enabled ? "true" : "false",
        st.faithful_mode ? "true" : "false",
        st.effective ? "true" : "false",
        st.pack_ready ? "true" : "false",
        st.cd_speed_accelerated ? "true" : "false",
        static_cast<unsigned>(st.pack_file_count),
        st.prepare_ms,
        static_cast<unsigned long long>(st.slus_served),
        static_cast<unsigned long long>(st.game_served),
        static_cast<unsigned long long>(st.slus_declined),
        static_cast<unsigned long long>(st.game_declined),
        static_cast<unsigned long long>(st.slus_wait_skipped),
        static_cast<unsigned long long>(st.game_wait_skipped),
        static_cast<unsigned long long>(st.game_precompute_uncharged),
        static_cast<unsigned long long>(st.game_unpack_uncharged),
        static_cast<unsigned long long>(st.game_vab_instant),
        static_cast<unsigned long long>(st.slus_bu_init_skipped),
        static_cast<unsigned long long>(st.bytes_served),
        static_cast<unsigned long long>(st.spu_bytes_uploaded));
    if (n < 0) return false;
    if (out_len) *out_len = static_cast<size_t>(n);
    return buf && buf_cap > static_cast<size_t>(n);
}

void tk_fast_load_set_host_ops_for_test(const TkFastLoadHostOps *ops) {
    FastLoadState &s = fl_state();
    if (ops) {
        s.test_ops = *ops;
        s.has_test_ops = true;
    } else {
        std::memset(&s.test_ops, 0, sizeof(s.test_ops));
        s.has_test_ops = false;
    }
}

void tk_fast_load_reset_for_test(void) {
    FastLoadState &s = fl_state();
    tk_fast_load_on_session_reset();
    s.enabled.store(true, std::memory_order_relaxed);
    s.faithful_mode.store(false, std::memory_order_relaxed);
    s.cd_speed_accelerated.store(false, std::memory_order_relaxed);
    std::memset(&s.test_ops, 0, sizeof(s.test_ops));
    s.has_test_ops = false;
}

int tk_fast_load_invoke_slus_start_for_test(struct CPUState *cpu) {
    return tk_ov_slus_cd_start(cpu);
}

int tk_fast_load_invoke_game_start_for_test(struct CPUState *cpu) {
    return tk_ov_game_cd_start(cpu);
}

int tk_fast_load_invoke_slus_wait_for_test(struct CPUState *cpu) {
    return tk_ov_slus_wait_bar(cpu);
}

int tk_fast_load_invoke_game_wait_for_test(struct CPUState *cpu) {
    return tk_ov_game_wait_bar(cpu);
}

int tk_fast_load_invoke_game_precompute_for_test(struct CPUState *cpu) {
    return tk_ov_game_precompute(cpu);
}

int tk_fast_load_invoke_game_unpack_for_test(struct CPUState *cpu) {
    return tk_ov_game_unpack(cpu);
}

int tk_fast_load_invoke_game_vab_trans_for_test(struct CPUState *cpu) {
    return tk_ov_game_vab_trans(cpu);
}

int tk_fast_load_invoke_slus_bu_init_for_test(struct CPUState *cpu) {
    return tk_ov_slus_bu_init(cpu);
}

}  // extern "C"

PSX_MOD_CONSTRUCTOR(tk_fast_load_register) {
    (void)tk_fast_load_init();
    (void)tk_fast_load_install_overrides();
    (void)psx_mod_register_activation_plugin(TK_PLUGIN_ID_FAST_LOAD, tk_fast_load_on_activate);
    (void)psx_mod_register_session_reset_plugin(TK_PLUGIN_ID_FAST_LOAD, tk_fast_load_on_session_reset);
    (void)psx_mod_register_vblank_plugin(TK_PLUGIN_ID_FAST_LOAD, tk_fast_load_on_vblank);
    (void)psx_mod_register_command(TK_CMD_FAST_LOAD, tk_fast_load_status_cmd);
}
