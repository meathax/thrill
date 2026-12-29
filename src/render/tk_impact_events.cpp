/*
 * tk_impact_events.cpp — Thrill Kill Remaster M1 / M9.1
 *                        Committed Combat Impact Event Stream & Overlay Ownership
 */

#include "tk_impact_events.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <vector>

namespace {

constexpr uint32_t kCheckpointMagic = 0x4C494B54u; /* "TKIL" little-endian */
constexpr uint32_t kCheckpointVersion = 1u;

/* =========================================================================
 * Portable FIPS 180-4 SHA-256 (zero external link dependencies)
 * ========================================================================= */

constexpr uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

inline uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

struct Sha256State {
    uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    uint64_t bit_len = 0;
    uint8_t  buf[64] = {};
    size_t   buf_len = 0;

    void compress(const uint8_t block[64]) {
        uint32_t w[64];
        for (size_t i = 0; i < 16u; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4u + 0u]) << 24) |
                   (static_cast<uint32_t>(block[i * 4u + 1u]) << 16) |
                   (static_cast<uint32_t>(block[i * 4u + 2u]) << 8) |
                   static_cast<uint32_t>(block[i * 4u + 3u]);
        }
        for (size_t i = 16u; i < 64u; ++i) {
            const uint32_t s0 = rotr32(w[i - 15u], 7u) ^ rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
            const uint32_t s1 = rotr32(w[i - 2u], 17u) ^ rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
            w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (size_t i = 0; i < 64u; ++i) {
            const uint32_t s1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t t1 = hh + s1 + ch + kSha256K[i] + w[i];
            const uint32_t s0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = s0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    void update(const uint8_t *data, size_t len) {
        if (!data || len == 0u) return;
        size_t off = 0u;
        while (off < len) {
            size_t take = 64u - buf_len;
            if (take > len - off) take = len - off;
            std::memcpy(buf + buf_len, data + off, take);
            buf_len += take;
            off += take;
            if (buf_len == 64u) {
                compress(buf);
                bit_len += 512u;
                buf_len = 0u;
            }
        }
    }

    void final(uint8_t out[TK_IMPACT_SHA256_BYTES]) {
        const uint64_t total_bits = bit_len + static_cast<uint64_t>(buf_len) * 8u;
        buf[buf_len++] = 0x80u;
        if (buf_len > 56u) {
            std::memset(buf + buf_len, 0, 64u - buf_len);
            compress(buf);
            buf_len = 0u;
        }
        std::memset(buf + buf_len, 0, 56u - buf_len);
        for (size_t i = 0; i < 8u; ++i) {
            buf[56u + i] = static_cast<uint8_t>((total_bits >> ((7u - i) * 8u)) & 0xFFu);
        }
        compress(buf);
        for (size_t i = 0; i < 8u; ++i) {
            out[i * 4u + 0u] = static_cast<uint8_t>((h[i] >> 24) & 0xFFu);
            out[i * 4u + 1u] = static_cast<uint8_t>((h[i] >> 16) & 0xFFu);
            out[i * 4u + 2u] = static_cast<uint8_t>((h[i] >> 8) & 0xFFu);
            out[i * 4u + 3u] = static_cast<uint8_t>(h[i] & 0xFFu);
        }
    }
};

/* =========================================================================
 * Verified Oct-1998 12-Overlay Table at 0x800EEC90
 * (Cross-verified against work/uncensored-probe/disc-profile-uncensored.json
 *  and src/title/tk_image_registry.c)
 * ========================================================================= */

const TkOverlaySpec kOverlaySpecs[TK_OVL_COUNT] = {
    {
        TK_OVL_NONE, "NONE", "<none>", 0u, 0u, 0u,
        "0000000000000000000000000000000000000000000000000000000000000000"
    },
    {
        TK_OVL_PRACTICE, "PRACTICE", "PSXDATA/PRACTICE.BIN",
        TK_OCT98_OVERLAY_BASE_VA, 13800u, TK_OCT98_OVERLAY_BASE_VA + 13800u,
        "229237f56a80e775c34e6a0b428726e90766b5b50a04443a0ecbcd08bfed3446"
    },
    {
        TK_OVL_KTOR, "KTOR", "PSXDATA/KILLS/TORTURE/KTOR.BIN",
        TK_OCT98_OVERLAY_BASE_VA, 18136u, TK_OCT98_OVERLAY_BASE_VA + 18136u,
        "f371abb77835520b2771a4d0ce068199c0c5162cce4e289dd8a1425cea8b0491"
    },
    {
        TK_OVL_KJES, "KJES", "PSXDATA/KILLS/JESTER/KJES.BIN",
        TK_OCT98_OVERLAY_BASE_VA, 11952u, TK_OCT98_OVERLAY_BASE_VA + 11952u,
        "21e75b0e0a5df4645a3e6b07252b65da5d06afcbcf79f88b07e541a1e4f14abc"
    },
    {
        TK_OVL_KDOC, "KDOC", "PSXDATA/KILLS/DOCTOR/KDOC.BIN",
        TK_OCT98_OVERLAY_BASE_VA, 17452u, TK_OCT98_OVERLAY_BASE_VA + 17452u,
        "972ab222b4d36660c1ce10a1705c63a9def4e57f52cf778192eb707d3f28d922"
    },
    {
        TK_OVL_KDOM, "KDOM", "PSXDATA/KILLS/DOMINA/KDOM.BIN",
        TK_OCT98_OVERLAY_BASE_VA, 14520u, TK_OCT98_OVERLAY_BASE_VA + 14520u,
        "931738740dceb2630ea8d3cb3f9a6615a2276c98ecafbfcb6b6c65b7caf92ccb"
    },
    {
        TK_OVL_KDMN, "KDMN", "PSXDATA/KILLS/DEMON/KDMN.BIN",
        TK_OCT98_OVERLAY_BASE_VA, 11948u, TK_OCT98_OVERLAY_BASE_VA + 11948u,
        "63d6fca2b65e6e9abfae70c1ad004700b07da5dda4c607c6c725982ebae463b8"
    },
    {
        TK_OVL_KIMP, "KIMP", "PSXDATA/KILLS/IMP/KIMP.BIN",
        TK_OCT98_OVERLAY_BASE_VA, 8844u, TK_OCT98_OVERLAY_BASE_VA + 8844u,
        "6e4536b1a6dd402311d42a765ac296212887e9c1c638b5b8d1e427ce48b78895"
    },
    {
        TK_OVL_KCAN, "KCAN", "PSXDATA/KILLS/CANIBAL/KCAN.BIN",
        TK_OCT98_OVERLAY_BASE_VA, 9780u, TK_OCT98_OVERLAY_BASE_VA + 9780u,
        "bfaa0f3f4de88137b6f57402a87311685ccef02bb2d83862a839c599ab04be11"
    },
    {
        TK_OVL_KHAF, "KHAF", "PSXDATA/KILLS/HAFFHAFF/KHAF.BIN",
        TK_OCT98_OVERLAY_BASE_VA, 16752u, TK_OCT98_OVERLAY_BASE_VA + 16752u,
        "9bb2cc5e9ef98eb84abc334b8f775bba5445fcc60b587e9584edb92338a455a5"
    },
    {
        TK_OVL_KCNT, "KCNT", "PSXDATA/KILLS/CONTORT/KCNT.BIN",
        TK_OCT98_OVERLAY_BASE_VA, 6860u, TK_OCT98_OVERLAY_BASE_VA + 6860u,
        "33d951de68260302bcad5f064d0a1925326fb49a242ff5bb81a13720be4ae5e3"
    },
    {
        TK_OVL_KAPE, "KAPE", "PSXDATA/KILLS/APE/KAPE.BIN",
        TK_OCT98_OVERLAY_BASE_VA, 22576u, TK_OCT98_OVERLAY_END_MAX_VA,
        "c6037f9a55abfb49f4b69c8472aa17f46b7827f6d70c9c46806a747ac0b1b4fc"
    },
    {
        TK_OVL_KFIR, "KFIR", "PSXDATA/KILLS/FIRE/KFIR.BIN",
        TK_OCT98_OVERLAY_BASE_VA, 18160u, TK_OCT98_OVERLAY_BASE_VA + 18160u,
        "7c714def40e62165a67e6da4ba1ca1909e8997486a695b04ae48d273b01efc42"
    },
    {
        TK_OVL_UNKNOWN, "UNKNOWN", "<unknown>",
        TK_OCT98_OVERLAY_BASE_VA, 0u, TK_OCT98_OVERLAY_BASE_VA,
        "0000000000000000000000000000000000000000000000000000000000000000"
    }
};

inline int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

bool sha256_matches_hex(const uint8_t digest[TK_IMPACT_SHA256_BYTES], const char *hex) {
    if (!digest || !hex) return false;
    for (size_t i = 0; i < TK_IMPACT_SHA256_BYTES; ++i) {
        const int hi = hex_nibble(hex[i * 2u + 0u]);
        const int lo = hex_nibble(hex[i * 2u + 1u]);
        if (hi < 0 || lo < 0) return false;
        if (digest[i] != static_cast<uint8_t>((hi << 4) | lo)) return false;
    }
    return hex[64] == '\0';
}

/* SplitMix64 avalanche finalizer for deterministic cosmetic_seed mixing. */
inline uint64_t splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

inline void fnv1a_update(uint64_t &h, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(data[i]);
        h *= 1099511628211ull;
    }
}

inline uint64_t fnv1a_bytes(const uint8_t *data, size_t len) {
    uint64_t h = 14695981039346656037ull;
    fnv1a_update(h, data, len);
    return h;
}

/* Compact little-endian packing helpers for checkpoint serialization. */
struct ByteWriter {
    uint8_t *dst = nullptr;
    size_t   cap = 0;
    size_t   pos = 0;
    bool     ok = true;

    void write_bytes(const void *src, size_t n) {
        if (!ok || pos + n > cap) {
            ok = false;
            return;
        }
        std::memcpy(dst + pos, src, n);
        pos += n;
    }
    void write_u8(uint8_t v) { write_bytes(&v, 1u); }
    void write_u32(uint32_t v) {
        uint8_t b[4] = {
            static_cast<uint8_t>(v & 0xFFu),
            static_cast<uint8_t>((v >> 8) & 0xFFu),
            static_cast<uint8_t>((v >> 16) & 0xFFu),
            static_cast<uint8_t>((v >> 24) & 0xFFu)
        };
        write_bytes(b, 4u);
    }
    void write_i32(int32_t v) { write_u32(static_cast<uint32_t>(v)); }
    void write_u64(uint64_t v) {
        write_u32(static_cast<uint32_t>(v & 0xFFFFFFFFull));
        write_u32(static_cast<uint32_t>(v >> 32));
    }
    void write_f32(float v) {
        uint32_t bits = 0u;
        std::memcpy(&bits, &v, 4u);
        write_u32(bits);
    }
};

struct ByteReader {
    const uint8_t *src = nullptr;
    size_t         len = 0;
    size_t         pos = 0;
    bool           ok = true;

    void read_bytes(void *dst, size_t n) {
        if (!ok || n > len - pos) {
            ok = false;
            return;
        }
        std::memcpy(dst, src + pos, n);
        pos += n;
    }
    uint8_t read_u8() {
        uint8_t v = 0u;
        read_bytes(&v, 1u);
        return v;
    }
    uint32_t read_u32() {
        uint8_t b[4] = {};
        read_bytes(b, 4u);
        return static_cast<uint32_t>(b[0]) |
               (static_cast<uint32_t>(b[1]) << 8) |
               (static_cast<uint32_t>(b[2]) << 16) |
               (static_cast<uint32_t>(b[3]) << 24);
    }
    int32_t read_i32() { return static_cast<int32_t>(read_u32()); }
    uint64_t read_u64() {
        const uint64_t lo = read_u32();
        const uint64_t hi = read_u32();
        return lo | (hi << 32);
    }
    float read_f32() {
        const uint32_t bits = read_u32();
        float v = 0.0f;
        std::memcpy(&v, &bits, 4u);
        return v;
    }
};

struct DedupWindow {
    uint64_t      match_epoch = 0;
    uint64_t      first_tick = 0;
    uint64_t      last_present_serial = 0;
    uint64_t      attacker_lifetime = 0;
    uint64_t      victim_lifetime = 0;
    uint32_t      move_id = 0;
    uint32_t      move_hit_index = 0;
    uint32_t      hurt_state_generation = 0;
    TkImpactPhase phase = TK_IMPACT_PHASE_NONE;
    uint64_t      overlay_gen = 0;
    bool          victim_active_hurt = false;
};

constexpr size_t kCheckpointHeaderBytes =
    4u + 4u + 8u + 8u + 4u + 4u + 32u + 4u + 4u + 4u + 4u + 8u;
/* magic(4) + version(4) + match_epoch(8) + overlay_gen(8) + overlay_kind(4) +
 * overlay_size(4) + overlay_hash(32) + blood_setting(4) + blood_src(4) +
 * blood_flags(4) + event_count(4) + checksum_fnv1a64(8) = 88 bytes */

constexpr size_t kCheckpointEventBytes =
    8u + 8u + 4u + 8u + 8u + 4u + 4u + 4u + 4u + 4u + 4u + 4u +
    12u + 12u + 12u + 12u + 4u + 8u + 32u + 8u + 4u + 4u;
/* 172 bytes per event */

constexpr uint32_t kMaxLedgerEventsCap = 65536u;
constexpr uint32_t kValidCheckpointHeaderFlags = 0x0Fu;
constexpr uint32_t kValidImpactEventFlags =
    TK_IMPACT_FLAG_FINISHER |
    TK_IMPACT_FLAG_STOCK_BLOOD_CONFIRMED |
    TK_IMPACT_FLAG_LIMB_HIDDEN_TRANSITION |
    TK_IMPACT_FLAG_MULTI_HIT;

} // namespace

struct TkImpactLedger {
    uint32_t                   max_events = TK_IMPACT_MAX_EVENTS;
    uint64_t                   match_epoch = 1u;
    uint64_t                   last_tick_with_events = 0u;
    bool                       has_last_tick_with_events = false;
    uint32_t                   next_seq_for_tick = 0u;
    TkBloodGateState           blood{};
    TkOverlayOwnership         overlay{};
    TkImpactLedgerStats        stats{};
    std::vector<TkImpactEvent> events;
    std::vector<DedupWindow>   dedup_windows;

    explicit TkImpactLedger(uint32_t cap)
        : max_events(cap == 0u ? TK_IMPACT_MAX_EVENTS
                               : std::min<uint32_t>(cap, kMaxLedgerEventsCap)) {
        events.reserve(std::min<uint32_t>(max_events, 256u));
        dedup_windows.reserve(TK_IMPACT_MAX_ACTIVE_HURT_WINDOWS);
        blood.setting = TK_BLOOD_UNPROVEN;
        blood.source = TK_BLOOD_SRC_NONE;
        blood.clear_all_remaster_blood = false;
        blood.allow_suppress_stock_blood = false;
        overlay.kind = TK_OVL_NONE;
        overlay.load_va = TK_OCT98_OVERLAY_BASE_VA;
        overlay.end_va_exclusive = TK_OCT98_OVERLAY_BASE_VA;
    }

    void clear_match_state(bool bump_epoch) {
        if (bump_epoch) {
            ++match_epoch;
        }
        events.clear();
        dedup_windows.clear();
        last_tick_with_events = 0u;
        has_last_tick_with_events = false;
        next_seq_for_tick = 0u;
    }
};

/* =========================================================================
 * Public C API Implementation
 * ========================================================================= */

extern "C" {

const TkOverlaySpec *tk_overlay_spec_get(TkOverlayKind kind) {
    if (static_cast<uint32_t>(kind) >= static_cast<uint32_t>(TK_OVL_COUNT)) {
        return nullptr;
    }
    return &kOverlaySpecs[kind];
}

const TkOverlaySpec *tk_overlay_spec_find_by_sha256(const uint8_t digest[TK_IMPACT_SHA256_BYTES]) {
    if (!digest) return nullptr;
    for (uint32_t i = 1u; i < static_cast<uint32_t>(TK_OVL_UNKNOWN); ++i) {
        if (sha256_matches_hex(digest, kOverlaySpecs[i].expected_sha256_hex)) {
            return &kOverlaySpecs[i];
        }
    }
    return nullptr;
}

const char *tk_overlay_kind_name(TkOverlayKind kind) {
    const TkOverlaySpec *spec = tk_overlay_spec_get(kind);
    return spec ? spec->name : "UNKNOWN";
}

const char *tk_impact_status_name(TkImpactSubmitStatus status) {
    switch (status) {
    case TK_IMPACT_COMMITTED:                  return "committed";
    case TK_IMPACT_REJECT_INVALID_ARGS:        return "invalid_args";
    case TK_IMPACT_REJECT_BLOOD_OFF:           return "blood_off";
    case TK_IMPACT_REJECT_BLOOD_UNPROVEN:      return "blood_unproven";
    case TK_IMPACT_REJECT_WHIFF:               return "whiff";
    case TK_IMPACT_REJECT_BLOCKED:             return "blocked";
    case TK_IMPACT_REJECT_UNCONFIRMED_OVERLAP: return "unconfirmed_overlap";
    case TK_IMPACT_REJECT_DUPLICATE:           return "duplicate";
    case TK_IMPACT_REJECT_REPEATED_PRESENT:    return "repeated_present";
    case TK_IMPACT_REJECT_INVALID_GEOMETRY:    return "invalid_geometry";
    case TK_IMPACT_REJECT_LEDGER_FULL:         return "ledger_full";
    case TK_IMPACT_REJECT_OVERLAY_MISMATCH:    return "overlay_mismatch";
    }
    return "unknown";
}

void tk_impact_sha256(const uint8_t *data, size_t len, uint8_t out_digest[TK_IMPACT_SHA256_BYTES]) {
    if (!out_digest) return;
    Sha256State st;
    st.update(data, len);
    st.final(out_digest);
}

uint64_t tk_impact_derive_cosmetic_seed(uint64_t match_epoch,
                                        uint64_t tick,
                                        uint32_t sequence,
                                        uint64_t attacker_lifetime,
                                        uint64_t victim_lifetime,
                                        uint32_t move_id) {
    /* Domain-separated SplitMix64 chain over strictly the 6 committed key fields. */
    uint64_t h = 0x544B494D50414354ull; /* "TKIMPACT" domain separator */
    h = splitmix64(h ^ match_epoch);
    h = splitmix64(h ^ tick);
    h = splitmix64(h ^ (static_cast<uint64_t>(sequence) * 0xD6E8FEB86659FD93ull));
    h = splitmix64(h ^ attacker_lifetime);
    h = splitmix64(h ^ victim_lifetime);
    h = splitmix64(h ^ (static_cast<uint64_t>(move_id) ^ 0xA0761D6478BD642Full));
    return (h != 0u) ? h : 0x1ull;
}

TkImpactLedger *tk_impact_ledger_create(uint32_t max_events) {
    try {
        return new (std::nothrow) TkImpactLedger(max_events);
    } catch (...) {
        return nullptr;
    }
}

void tk_impact_ledger_destroy(TkImpactLedger *ledger) {
    delete ledger;
}

void tk_impact_ledger_on_round_reset(TkImpactLedger *ledger) {
    if (!ledger) return;
    ledger->clear_match_state(true);
    ++ledger->stats.round_resets;
}

void tk_impact_ledger_on_rematch(TkImpactLedger *ledger) {
    if (!ledger) return;
    ledger->clear_match_state(true);
    ++ledger->stats.rematch_resets;
}

void tk_impact_ledger_on_camera_cut(TkImpactLedger *ledger) {
    if (!ledger) return;
    /* Per remaster.md M9.1: camera cuts clear image history while preserving
     * physical stains and committed combat events. */
    ++ledger->stats.camera_cuts_preserved_stains;
}

void tk_impact_ledger_observe_options_sprite(TkImpactLedger *ledger, uint32_t sprite_index) {
    if (!ledger) return;
    ledger->blood.last_options_sprite_idx = sprite_index;
    if (sprite_index == TK_OPTIONS_SPR_BLOOD_ON_IDX) {
        tk_impact_ledger_set_blood_gate(ledger, TK_BLOOD_ON, TK_BLOOD_SRC_OPTIONS_SPR,
                                        ledger->blood.combat_gate_confirmed);
    } else if (sprite_index == TK_OPTIONS_SPR_BLOOD_OFF_IDX) {
        tk_impact_ledger_set_blood_gate(ledger, TK_BLOOD_OFF, TK_BLOOD_SRC_OPTIONS_SPR, true);
    }
}

void tk_impact_ledger_set_blood_gate(TkImpactLedger *ledger,
                                     TkBloodSetting setting,
                                     TkBloodGateSource source,
                                     bool combat_gate_confirmed) {
    if (!ledger) return;
    const TkBloodSetting prev = ledger->blood.setting;
    ledger->blood.setting = setting;
    ledger->blood.source = source;
    ledger->blood.combat_gate_confirmed = combat_gate_confirmed;
    if (prev != setting) {
        ++ledger->blood.toggle_count;
    }

    if (setting == TK_BLOOD_OFF) {
        ledger->blood.clear_all_remaster_blood = true;
        ledger->blood.allow_suppress_stock_blood = false;
        ledger->events.clear();
        ledger->dedup_windows.clear();
        ledger->last_tick_with_events = 0u;
        ledger->has_last_tick_with_events = false;
        ledger->next_seq_for_tick = 0u;
        ++ledger->stats.blood_off_clears;
    } else if (setting == TK_BLOOD_ON) {
        ledger->blood.clear_all_remaster_blood = false;
        ledger->blood.allow_suppress_stock_blood = combat_gate_confirmed;
    } else {
        ledger->blood.clear_all_remaster_blood = false;
        ledger->blood.allow_suppress_stock_blood = false;
    }
}

void tk_impact_ledger_get_blood_gate(const TkImpactLedger *ledger, TkBloodGateState *out_state) {
    if (!out_state) return;
    std::memset(out_state, 0, sizeof(*out_state));
    if (!ledger) return;
    *out_state = ledger->blood;
}

void tk_impact_ledger_acknowledge_blood_clear(TkImpactLedger *ledger) {
    if (!ledger) return;
    /* Keep clear_all_remaster_blood latched while setting remains OFF only if
     * caller wants to re-poll; once acknowledged, reset only if setting != OFF. */
    if (ledger->blood.setting != TK_BLOOD_OFF) {
        ledger->blood.clear_all_remaster_blood = false;
    }
}

bool tk_impact_ledger_on_overlay_load(TkImpactLedger *ledger,
                                      TkOverlayKind hinted_kind,
                                      uint32_t load_va,
                                      const uint8_t *overlay_bytes,
                                      uint32_t byte_size,
                                      bool clear_match_on_practice,
                                      TkOverlayOwnership *out_ownership) {
    if (!ledger || !overlay_bytes || byte_size == 0u) return false;
    /* Validate exact Oct-1998 shared overlay load address & KAPE max span. */
    const uint32_t canon_va = 0x80000000u | (load_va & 0x1FFFFFFFu);
    if (canon_va != TK_OCT98_OVERLAY_BASE_VA) return false;
    if (byte_size > TK_OCT98_OVERLAY_KAPE_MAX_BYTES) return false;

    uint8_t digest[TK_IMPACT_SHA256_BYTES];
    tk_impact_sha256(overlay_bytes, byte_size, digest);

    const uint32_t prev_size = ledger->overlay.active ? ledger->overlay.byte_size : 0u;
    const uint64_t prev_gen = ledger->overlay.overlay_gen;
    const TkOverlayKind prev_kind = ledger->overlay.kind;

    const TkOverlaySpec *matched = tk_overlay_spec_find_by_sha256(digest);
    TkOverlayKind resolved_kind = TK_OVL_UNKNOWN;
    bool digest_verified = false;
    if (matched) {
        resolved_kind = matched->kind;
        digest_verified = (byte_size == matched->byte_size);
    } else if (hinted_kind > TK_OVL_NONE && hinted_kind < TK_OVL_UNKNOWN) {
        resolved_kind = hinted_kind;
        const TkOverlaySpec *hint_spec = tk_overlay_spec_get(hinted_kind);
        digest_verified = (hint_spec != nullptr &&
                           byte_size == hint_spec->byte_size &&
                           sha256_matches_hex(digest, hint_spec->expected_sha256_hex));
    }

    ledger->overlay.kind = resolved_kind;
    ledger->overlay.overlay_gen = prev_gen + 1u;
    ledger->overlay.load_va = canon_va;
    ledger->overlay.byte_size = byte_size;
    ledger->overlay.end_va_exclusive = canon_va + byte_size;
    if (prev_size > byte_size) {
        ledger->overlay.stale_tail_start_va = canon_va + byte_size;
        ledger->overlay.stale_tail_bytes = prev_size - byte_size;
    } else {
        ledger->overlay.stale_tail_start_va = 0u;
        ledger->overlay.stale_tail_bytes = 0u;
    }
    std::memcpy(ledger->overlay.overlay_hash, digest, TK_IMPACT_SHA256_BYTES);
    ledger->overlay.digest_verified = digest_verified;
    ledger->overlay.active = true;
    ++ledger->stats.overlay_swaps;

    /* Invalidate prior overlay-owned finisher events/attachments on any genuine
     * ownership change at 0x800EEC90 while preserving regular non-finisher actor stains
     * unless transitioning into/out of Practice with clear_match_on_practice. */
    if (clear_match_on_practice &&
        (resolved_kind == TK_OVL_PRACTICE || prev_kind == TK_OVL_PRACTICE)) {
        const size_t removed = ledger->events.size();
        ledger->clear_match_state(true);
        if (removed > 0u) {
            ++ledger->stats.overlay_attachment_invalidations;
        }
        ++ledger->stats.practice_resets;
    } else if (prev_gen > 0u) {
        const size_t before = ledger->events.size();
        ledger->events.erase(
            std::remove_if(ledger->events.begin(), ledger->events.end(),
                           [prev_gen](const TkImpactEvent &ev) {
                               return (ev.flags & TK_IMPACT_FLAG_FINISHER) != 0u &&
                                      ev.overlay_gen == prev_gen;
                           }),
            ledger->events.end());
        ledger->dedup_windows.erase(
            std::remove_if(ledger->dedup_windows.begin(), ledger->dedup_windows.end(),
                           [prev_gen](const DedupWindow &w) {
                               return (w.phase == TK_IMPACT_PHASE_FINISHER_BEAT ||
                                       w.phase == TK_IMPACT_PHASE_FINISHER_DISMEMBER) &&
                                      w.overlay_gen == prev_gen;
                           }),
            ledger->dedup_windows.end());
        if (ledger->events.size() != before || prev_kind != TK_OVL_NONE) {
            ++ledger->stats.overlay_attachment_invalidations;
        }
    }

    if (out_ownership) {
        *out_ownership = ledger->overlay;
    }
    return true;
}

void tk_impact_ledger_get_overlay(const TkImpactLedger *ledger, TkOverlayOwnership *out_ownership) {
    if (!out_ownership) return;
    std::memset(out_ownership, 0, sizeof(*out_ownership));
    if (!ledger) return;
    *out_ownership = ledger->overlay;
}

TkImpactSubmitStatus tk_impact_ledger_submit(TkImpactLedger *ledger,
                                             const TkImpactCandidate *cand,
                                             TkImpactEvent *out_committed) {
    if (!ledger || !cand) return TK_IMPACT_REJECT_INVALID_ARGS;
    ++ledger->stats.total_submitted;

    /* 1. Blood gate enforcement: BLOOD=OFF immediately halts all new events. */
    if (ledger->blood.setting == TK_BLOOD_OFF) {
        ledger->blood.clear_all_remaster_blood = true;
        ++ledger->stats.rejected_blood_off;
        return TK_IMPACT_REJECT_BLOOD_OFF;
    }
    if (ledger->blood.setting == TK_BLOOD_UNPROVEN) {
        ++ledger->stats.rejected_blood_unproven;
        return TK_IMPACT_REJECT_BLOOD_UNPROVEN;
    }

    /* 2. Strict combat transition gating (never whiffs, blocks, or screen overlap). */
    if (cand->contact_kind == TK_CONTACT_WHIFF) {
        ++ledger->stats.rejected_whiff;
        return TK_IMPACT_REJECT_WHIFF;
    }
    if (cand->contact_kind == TK_CONTACT_BLOCKED) {
        ++ledger->stats.rejected_blocked;
        return TK_IMPACT_REJECT_BLOCKED;
    }
    if (cand->contact_kind == TK_CONTACT_SCREEN_OVERLAP_ONLY ||
        cand->contact_kind == TK_CONTACT_UNKNOWN ||
        !cand->hurt_state_entered ||
        cand->phase == TK_IMPACT_PHASE_NONE) {
        ++ledger->stats.rejected_unconfirmed_overlap;
        return TK_IMPACT_REJECT_UNCONFIRMED_OVERLAP;
    }

    /* 3. Finisher overlay ownership verification. */
    const bool is_finisher = (cand->contact_kind == TK_CONTACT_CONFIRMED_FINISHER) ||
                             (cand->phase == TK_IMPACT_PHASE_FINISHER_BEAT) ||
                             (cand->phase == TK_IMPACT_PHASE_FINISHER_DISMEMBER);
    if (cand->expected_overlay_gen != 0u &&
        (!ledger->overlay.active || ledger->overlay.overlay_gen != cand->expected_overlay_gen)) {
        ++ledger->stats.rejected_overlay_mismatch;
        return TK_IMPACT_REJECT_OVERLAY_MISMATCH;
    }
    if (is_finisher && (!ledger->overlay.active || ledger->overlay.kind == TK_OVL_PRACTICE)) {
        ++ledger->stats.rejected_overlay_mismatch;
        return TK_IMPACT_REJECT_OVERLAY_MISMATCH;
    }

    /* 4. Geometry & scalar validation (finite positions, unitizable normal, barycentrics). */
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(cand->position[i]) ||
            !std::isfinite(cand->normal[i]) ||
            !std::isfinite(cand->relative_velocity[i]) ||
            !std::isfinite(cand->barycentrics[i])) {
            ++ledger->stats.rejected_invalid_geometry;
            return TK_IMPACT_REJECT_INVALID_GEOMETRY;
        }
    }
    if (!std::isfinite(cand->severity) || cand->severity <= 0.0f) {
        ++ledger->stats.rejected_invalid_geometry;
        return TK_IMPACT_REJECT_INVALID_GEOMETRY;
    }

    const float bsum = cand->barycentrics[0] + cand->barycentrics[1] + cand->barycentrics[2];
    if (cand->barycentrics[0] < -1e-4f || cand->barycentrics[1] < -1e-4f ||
        cand->barycentrics[2] < -1e-4f || std::fabs(bsum - 1.0f) > 1e-2f) {
        ++ledger->stats.rejected_invalid_geometry;
        return TK_IMPACT_REJECT_INVALID_GEOMETRY;
    }

    const float nlen = std::sqrt(cand->normal[0] * cand->normal[0] +
                                 cand->normal[1] * cand->normal[1] +
                                 cand->normal[2] * cand->normal[2]);
    if (!std::isfinite(nlen) || nlen < 1e-6f) {
        ++ledger->stats.rejected_invalid_geometry;
        return TK_IMPACT_REJECT_INVALID_GEOMETRY;
    }

    /* 5. Deduplication across repeated presents, same-tick duplicates, and
     *    held hurt-state frames while allowing simultaneous hits and genuine multi-hit steps. */
    for (auto &w : ledger->dedup_windows) {
        if (w.match_epoch != ledger->match_epoch) continue;
        const bool same_pair_move =
            (w.attacker_lifetime == cand->attacker_lifetime) &&
            (w.victim_lifetime == cand->victim_lifetime) &&
            (w.move_id == cand->move_id) &&
            (w.move_hit_index == cand->move_hit_index) &&
            (w.phase == cand->phase);
        if (!same_pair_move) continue;

        /* Exact same tick => duplicate callback or repeated present of that tick. */
        if (w.first_tick == cand->tick) {
            if (cand->present_serial != 0u && cand->present_serial != w.last_present_serial) {
                w.last_present_serial = cand->present_serial;
                ++ledger->stats.rejected_repeated_present;
                return TK_IMPACT_REJECT_REPEATED_PRESENT;
            }
            ++ledger->stats.rejected_duplicate;
            return TK_IMPACT_REJECT_DUPLICATE;
        }

        /* Victim is still in the exact same hurt-state generation (e.g., hit-stop hold
         * or slow-motion frame repeat) without a new hit step or recovery transition. */
        if (w.victim_active_hurt &&
            cand->hurt_state_generation == w.hurt_state_generation) {
            ++ledger->stats.rejected_duplicate;
            return TK_IMPACT_REJECT_DUPLICATE;
        }
    }

    /* 6. Capacity guard. */
    if (ledger->events.size() >= ledger->max_events) {
        ++ledger->stats.rejected_ledger_full;
        return TK_IMPACT_REJECT_LEDGER_FULL;
    }

    /* Post-clamp barycentric re-normalization so b0+b1+b2 == 1.0 even when a
     * component was within [-1e-4, 0). */
    float clamped_b[3];
    for (int i = 0; i < 3; ++i) {
        clamped_b[i] = (cand->barycentrics[i] > 0.0f) ? cand->barycentrics[i] : 0.0f;
    }
    const float clamped_bsum = clamped_b[0] + clamped_b[1] + clamped_b[2];
    if (!std::isfinite(clamped_bsum) || clamped_bsum <= 1e-6f) {
        ++ledger->stats.rejected_invalid_geometry;
        return TK_IMPACT_REJECT_INVALID_GEOMETRY;
    }

    /* 7. Allocate monotonic per-tick sequence (distinguishes simultaneous hits!). */
    uint32_t seq = 0u;
    uint64_t next_last_tick = ledger->last_tick_with_events;
    bool next_has_last_tick = ledger->has_last_tick_with_events;
    uint32_t next_seq_after = ledger->next_seq_for_tick;
    if (ledger->has_last_tick_with_events && cand->tick == ledger->last_tick_with_events) {
        seq = ledger->next_seq_for_tick;
        next_seq_after = seq + 1u;
    } else {
        /* Scan existing events for this tick in case of non-contiguous tick lookup,
         * otherwise start at 0. */
        for (const auto &existing : ledger->events) {
            if (existing.match_epoch == ledger->match_epoch && existing.tick == cand->tick) {
                if (existing.sequence >= seq) seq = existing.sequence + 1u;
            }
        }
        next_last_tick = cand->tick;
        next_has_last_tick = true;
        next_seq_after = seq + 1u;
    }

    /* 8. Commit immutable value-only TkImpactEvent. */
    TkImpactEvent ev{};
    ev.match_epoch = ledger->match_epoch;
    ev.tick = cand->tick;
    ev.sequence = seq;
    ev.attacker_lifetime = cand->attacker_lifetime;
    ev.victim_lifetime = cand->victim_lifetime;
    ev.attacker_slot = cand->attacker_slot;
    ev.victim_slot = cand->victim_slot;
    ev.move_id = cand->move_id;
    ev.move_hit_index = cand->move_hit_index;
    ev.confirmed_phase = cand->phase;
    ev.surface_part = cand->surface_part;
    ev.triangle = cand->triangle;

    const float inv_bsum = 1.0f / clamped_bsum;
    for (int i = 0; i < 3; ++i) {
        ev.barycentrics[i] = clamped_b[i] * inv_bsum;
        ev.position[i] = cand->position[i];
        ev.normal[i] = cand->normal[i] / nlen;
        ev.relative_velocity[i] = cand->relative_velocity[i];
    }
    ev.severity = std::min(std::max(cand->severity, 1e-4f), 1.0f);
    ev.cosmetic_seed = tk_impact_derive_cosmetic_seed(
        ev.match_epoch, ev.tick, ev.sequence,
        ev.attacker_lifetime, ev.victim_lifetime, ev.move_id);

    if (ledger->overlay.active) {
        std::memcpy(ev.overlay_hash, ledger->overlay.overlay_hash, TK_IMPACT_SHA256_BYTES);
        ev.overlay_gen = ledger->overlay.overlay_gen;
        ev.overlay_kind = ledger->overlay.kind;
    } else {
        std::memset(ev.overlay_hash, 0, TK_IMPACT_SHA256_BYTES);
        ev.overlay_gen = 0u;
        ev.overlay_kind = TK_OVL_NONE;
    }

    ev.flags = TK_IMPACT_FLAG_NONE;
    if (is_finisher) ev.flags |= TK_IMPACT_FLAG_FINISHER;
    if (cand->stock_blood_seen) ev.flags |= TK_IMPACT_FLAG_STOCK_BLOOD_CONFIRMED;
    if (cand->limb_hidden_changed) ev.flags |= TK_IMPACT_FLAG_LIMB_HIDDEN_TRANSITION;
    if (cand->move_hit_index > 0u || cand->phase == TK_IMPACT_PHASE_MULTI_HIT_STEP) {
        ev.flags |= TK_IMPACT_FLAG_MULTI_HIT;
    }

    /* Record active dedup window (evict oldest if cap reached). */
    DedupWindow win{};
    win.match_epoch = ev.match_epoch;
    win.first_tick = ev.tick;
    win.last_present_serial = cand->present_serial;
    win.attacker_lifetime = ev.attacker_lifetime;
    win.victim_lifetime = ev.victim_lifetime;
    win.move_id = ev.move_id;
    win.move_hit_index = ev.move_hit_index;
    win.hurt_state_generation = cand->hurt_state_generation;
    win.phase = ev.confirmed_phase;
    win.overlay_gen = ev.overlay_gen;
    win.victim_active_hurt = true;

    try {
        ledger->events.push_back(ev);
    } catch (...) {
        ++ledger->stats.rejected_ledger_full;
        return TK_IMPACT_REJECT_LEDGER_FULL;
    }
    try {
        if (ledger->dedup_windows.size() >= TK_IMPACT_MAX_ACTIVE_HURT_WINDOWS) {
            ledger->dedup_windows.erase(ledger->dedup_windows.begin());
        }
        ledger->dedup_windows.push_back(win);
    } catch (...) {
        ledger->events.pop_back();
        ++ledger->stats.rejected_ledger_full;
        return TK_IMPACT_REJECT_LEDGER_FULL;
    }

    ledger->last_tick_with_events = next_last_tick;
    ledger->has_last_tick_with_events = next_has_last_tick;
    ledger->next_seq_for_tick = next_seq_after;
    ++ledger->stats.total_committed;

    if (out_committed) {
        *out_committed = ev;
    }
    return TK_IMPACT_COMMITTED;
}

void tk_impact_ledger_note_victim_recovered(TkImpactLedger *ledger, uint64_t victim_lifetime) {
    if (!ledger) return;
    for (auto &w : ledger->dedup_windows) {
        if (w.victim_lifetime == victim_lifetime) {
            w.victim_active_hurt = false;
        }
    }
}

uint32_t tk_impact_ledger_compact(TkImpactLedger *ledger, uint32_t keep) {
    if (!ledger || ledger->events.size() <= keep) return 0u;
    const size_t drop = ledger->events.size() - keep;
    ledger->events.erase(ledger->events.begin(), ledger->events.begin() + static_cast<std::ptrdiff_t>(drop));
    return static_cast<uint32_t>(drop);
}

void tk_impact_ledger_rewind(TkImpactLedger *ledger, uint64_t tick) {
    if (!ledger) return;
    auto &ev = ledger->events;
    auto &win = ledger->dedup_windows;
    ev.erase(std::remove_if(ev.begin(), ev.end(), [&](const TkImpactEvent &e) { return e.tick > tick; }), ev.end());
    win.erase(std::remove_if(win.begin(), win.end(), [&](const DedupWindow &w) { return w.first_tick > tick; }), win.end());
    ledger->has_last_tick_with_events = false;
    ledger->next_seq_for_tick = 0u;
}

uint64_t tk_impact_ledger_match_epoch(const TkImpactLedger *ledger) {
    return ledger ? ledger->match_epoch : 0u;
}

uint32_t tk_impact_ledger_event_count(const TkImpactLedger *ledger) {
    return ledger ? static_cast<uint32_t>(ledger->events.size()) : 0u;
}

const TkImpactEvent *tk_impact_ledger_events(const TkImpactLedger *ledger, uint32_t *out_count) {
    if (!ledger) {
        if (out_count) *out_count = 0u;
        return nullptr;
    }
    if (out_count) *out_count = static_cast<uint32_t>(ledger->events.size());
    return ledger->events.empty() ? nullptr : ledger->events.data();
}

uint32_t tk_impact_ledger_active_overlay_event_count(const TkImpactLedger *ledger,
                                                     uint64_t overlay_gen) {
    if (!ledger || overlay_gen == 0u) return 0u;
    uint32_t count = 0u;
    for (const auto &ev : ledger->events) {
        if (ev.overlay_gen == overlay_gen) ++count;
    }
    return count;
}

void tk_impact_ledger_get_stats(const TkImpactLedger *ledger, TkImpactLedgerStats *out_stats) {
    if (!out_stats) return;
    std::memset(out_stats, 0, sizeof(*out_stats));
    if (!ledger) return;
    *out_stats = ledger->stats;
}

size_t tk_impact_ledger_checkpoint_size(const TkImpactLedger *ledger) {
    if (!ledger) return 0u;
    return kCheckpointHeaderBytes + ledger->events.size() * kCheckpointEventBytes;
}

bool tk_impact_ledger_serialize(const TkImpactLedger *ledger,
                                uint8_t *out_buf,
                                size_t capacity,
                                size_t *out_written) {
    if (out_written) *out_written = 0u;
    if (!ledger || !out_buf) return false;
    const size_t needed = tk_impact_ledger_checkpoint_size(ledger);
    if (capacity < needed) return false;

    ByteWriter w{out_buf, capacity, 0u, true};
    w.write_u32(kCheckpointMagic);
    w.write_u32(kCheckpointVersion);
    w.write_u64(ledger->match_epoch);
    w.write_u64(ledger->overlay.overlay_gen);
    w.write_u32(static_cast<uint32_t>(ledger->overlay.kind));
    w.write_u32(ledger->overlay.byte_size);
    w.write_bytes(ledger->overlay.overlay_hash, TK_IMPACT_SHA256_BYTES);
    w.write_u32(static_cast<uint32_t>(ledger->blood.setting));
    w.write_u32(static_cast<uint32_t>(ledger->blood.source));
    uint32_t flags = 0u;
    if (ledger->blood.combat_gate_confirmed) flags |= 1u;
    if (ledger->blood.clear_all_remaster_blood) flags |= 2u;
    if (ledger->overlay.active) flags |= 4u;
    if (ledger->overlay.digest_verified) flags |= 8u;
    w.write_u32(flags);
    w.write_u32(static_cast<uint32_t>(ledger->events.size()));
    const size_t checksum_pos = w.pos;
    w.write_u64(0u); /* placeholder for trailing payload+header checksum */

    for (const auto &ev : ledger->events) {
        w.write_u64(ev.match_epoch);
        w.write_u64(ev.tick);
        w.write_u32(ev.sequence);
        w.write_u64(ev.attacker_lifetime);
        w.write_u64(ev.victim_lifetime);
        w.write_i32(ev.attacker_slot);
        w.write_i32(ev.victim_slot);
        w.write_u32(ev.move_id);
        w.write_u32(ev.move_hit_index);
        w.write_u32(static_cast<uint32_t>(ev.confirmed_phase));
        w.write_u32(ev.surface_part);
        w.write_u32(ev.triangle);
        for (int i = 0; i < 3; ++i) w.write_f32(ev.barycentrics[i]);
        for (int i = 0; i < 3; ++i) w.write_f32(ev.position[i]);
        for (int i = 0; i < 3; ++i) w.write_f32(ev.normal[i]);
        for (int i = 0; i < 3; ++i) w.write_f32(ev.relative_velocity[i]);
        w.write_f32(ev.severity);
        w.write_u64(ev.cosmetic_seed);
        w.write_bytes(ev.overlay_hash, TK_IMPACT_SHA256_BYTES);
        w.write_u64(ev.overlay_gen);
        w.write_u32(static_cast<uint32_t>(ev.overlay_kind));
        w.write_u32(ev.flags);
    }

    if (!w.ok || w.pos != needed) return false;

    const uint64_t csum = fnv1a_bytes(out_buf, needed);
    ByteWriter cw{out_buf + checksum_pos, 8u, 0u, true};
    cw.write_u64(csum);
    if (out_written) *out_written = needed;
    return true;
}

bool tk_impact_ledger_deserialize(TkImpactLedger *ledger,
                                  const uint8_t *buf,
                                  size_t len) {
    if (!ledger) return false;

    auto fail_safe_reset = [&]() -> bool {
        ledger->clear_match_state(true);
        ++ledger->stats.checkpoint_corrupt_resets;
        return false;
    };

    try {
        if (!buf || len < kCheckpointHeaderBytes) {
            return fail_safe_reset();
        }

        ByteReader r{buf, len, 0u, true};
        const uint32_t magic = r.read_u32();
        const uint32_t version = r.read_u32();
        const uint64_t match_epoch = r.read_u64();
        const uint64_t overlay_gen = r.read_u64();
        const uint32_t overlay_kind_raw = r.read_u32();
        const uint32_t overlay_size = r.read_u32();
        uint8_t overlay_hash[TK_IMPACT_SHA256_BYTES];
        r.read_bytes(overlay_hash, TK_IMPACT_SHA256_BYTES);
        const uint32_t blood_setting_raw = r.read_u32();
        const uint32_t blood_src_raw = r.read_u32();
        const uint32_t flags = r.read_u32();
        const uint32_t event_count = r.read_u32();
        const size_t checksum_pos = r.pos;
        const uint64_t stored_csum = r.read_u64();

        if (!r.ok || magic != kCheckpointMagic || version != kCheckpointVersion) {
            return fail_safe_reset();
        }
        if (overlay_kind_raw >= static_cast<uint32_t>(TK_OVL_COUNT) ||
            overlay_size > TK_OCT98_OVERLAY_KAPE_MAX_BYTES ||
            blood_setting_raw > static_cast<uint32_t>(TK_BLOOD_OFF) ||
            blood_src_raw > static_cast<uint32_t>(TK_BLOOD_SRC_EXPLICIT_TEST) ||
            (flags & ~kValidCheckpointHeaderFlags) != 0u ||
            event_count > ledger->max_events ||
            static_cast<size_t>(event_count) > (SIZE_MAX - kCheckpointHeaderBytes) / kCheckpointEventBytes) {
            return fail_safe_reset();
        }

        const size_t expected_len = kCheckpointHeaderBytes +
                                    static_cast<size_t>(event_count) * kCheckpointEventBytes;
        if (len != expected_len) {
            return fail_safe_reset();
        }

        /* Streaming FNV-1a integrity check with the 8-byte checksum slot treated as zero. */
        uint64_t actual_csum = 14695981039346656037ull;
        const uint8_t zero8[8] = {};
        fnv1a_update(actual_csum, buf, checksum_pos);
        fnv1a_update(actual_csum, zero8, sizeof(zero8));
        if (checksum_pos + 8u < len) {
            fnv1a_update(actual_csum, buf + checksum_pos + 8u, len - (checksum_pos + 8u));
        }
        if (actual_csum != stored_csum) {
            return fail_safe_reset();
        }

        std::vector<TkImpactEvent> parsed;
        parsed.reserve(event_count);
        for (uint32_t i = 0; i < event_count; ++i) {
            TkImpactEvent ev{};
            ev.match_epoch = r.read_u64();
            ev.tick = r.read_u64();
            ev.sequence = r.read_u32();
            ev.attacker_lifetime = r.read_u64();
            ev.victim_lifetime = r.read_u64();
            ev.attacker_slot = r.read_i32();
            ev.victim_slot = r.read_i32();
            ev.move_id = r.read_u32();
            ev.move_hit_index = r.read_u32();
            const uint32_t phase_raw = r.read_u32();
            ev.surface_part = r.read_u32();
            ev.triangle = r.read_u32();
            for (int k = 0; k < 3; ++k) ev.barycentrics[k] = r.read_f32();
            for (int k = 0; k < 3; ++k) ev.position[k] = r.read_f32();
            for (int k = 0; k < 3; ++k) ev.normal[k] = r.read_f32();
            for (int k = 0; k < 3; ++k) ev.relative_velocity[k] = r.read_f32();
            ev.severity = r.read_f32();
            ev.cosmetic_seed = r.read_u64();
            r.read_bytes(ev.overlay_hash, TK_IMPACT_SHA256_BYTES);
            ev.overlay_gen = r.read_u64();
            const uint32_t ev_ovl_raw = r.read_u32();
            ev.flags = r.read_u32();

            if (!r.ok ||
                ev.match_epoch != match_epoch ||
                phase_raw == static_cast<uint32_t>(TK_IMPACT_PHASE_NONE) ||
                phase_raw > static_cast<uint32_t>(TK_IMPACT_PHASE_FINISHER_DISMEMBER) ||
                ev_ovl_raw >= static_cast<uint32_t>(TK_OVL_COUNT) ||
                (ev.flags & ~kValidImpactEventFlags) != 0u) {
                return fail_safe_reset();
            }

            bool geom_ok = std::isfinite(ev.severity) && ev.severity > 0.0f && ev.severity <= 1.0f;
            for (int k = 0; k < 3 && geom_ok; ++k) {
                if (!std::isfinite(ev.barycentrics[k]) || ev.barycentrics[k] < -1e-4f ||
                    !std::isfinite(ev.position[k]) ||
                    !std::isfinite(ev.normal[k]) ||
                    !std::isfinite(ev.relative_velocity[k])) {
                    geom_ok = false;
                }
            }
            if (!geom_ok) {
                return fail_safe_reset();
            }
            const float bsum = ev.barycentrics[0] + ev.barycentrics[1] + ev.barycentrics[2];
            const float nlen = std::sqrt(ev.normal[0] * ev.normal[0] +
                                         ev.normal[1] * ev.normal[1] +
                                         ev.normal[2] * ev.normal[2]);
            if (!std::isfinite(bsum) || std::fabs(bsum - 1.0f) > 1e-2f ||
                !std::isfinite(nlen) || nlen < 1e-3f || nlen > 1.05f) {
                return fail_safe_reset();
            }

            ev.confirmed_phase = static_cast<TkImpactPhase>(phase_raw);
            ev.overlay_kind = static_cast<TkOverlayKind>(ev_ovl_raw);

            /* Verify deterministic cosmetic_seed integrity against the 6-tuple key. */
            const uint64_t expected_seed = tk_impact_derive_cosmetic_seed(
                ev.match_epoch, ev.tick, ev.sequence,
                ev.attacker_lifetime, ev.victim_lifetime, ev.move_id);
            if (ev.cosmetic_seed != expected_seed) {
                return fail_safe_reset();
            }
            parsed.push_back(ev);
        }

        if (!r.ok || r.pos != len) {
            return fail_safe_reset();
        }

        ledger->match_epoch = match_epoch;
        ledger->overlay.overlay_gen = overlay_gen;
        ledger->overlay.kind = static_cast<TkOverlayKind>(overlay_kind_raw);
        ledger->overlay.load_va = TK_OCT98_OVERLAY_BASE_VA;
        ledger->overlay.byte_size = overlay_size;
        ledger->overlay.end_va_exclusive = TK_OCT98_OVERLAY_BASE_VA + overlay_size;
        ledger->overlay.stale_tail_start_va = 0u;
        ledger->overlay.stale_tail_bytes = 0u;
        std::memcpy(ledger->overlay.overlay_hash, overlay_hash, TK_IMPACT_SHA256_BYTES);
        ledger->overlay.active = (flags & 4u) != 0u;
        ledger->overlay.digest_verified = (flags & 8u) != 0u;

        ledger->blood.setting = static_cast<TkBloodSetting>(blood_setting_raw);
        ledger->blood.source = static_cast<TkBloodGateSource>(blood_src_raw);
        ledger->blood.combat_gate_confirmed = (flags & 1u) != 0u;
        ledger->blood.clear_all_remaster_blood =
            (flags & 2u) != 0u || (ledger->blood.setting == TK_BLOOD_OFF);
        ledger->blood.allow_suppress_stock_blood =
            (ledger->blood.setting == TK_BLOOD_ON) && ledger->blood.combat_gate_confirmed;

        ledger->dedup_windows.clear();
        ledger->last_tick_with_events = 0u;
        ledger->has_last_tick_with_events = false;
        ledger->next_seq_for_tick = 0u;

        if (ledger->blood.setting == TK_BLOOD_OFF) {
            ledger->events.clear();
        } else {
            ledger->events = std::move(parsed);
            const size_t total = ledger->events.size();
            const size_t tail_start = (total > TK_IMPACT_MAX_ACTIVE_HURT_WINDOWS)
                                          ? (total - TK_IMPACT_MAX_ACTIVE_HURT_WINDOWS)
                                          : 0u;
            for (size_t i = 0; i < total; ++i) {
                const auto &ev = ledger->events[i];
                if (i >= tail_start) {
                    DedupWindow win{};
                    win.match_epoch = ev.match_epoch;
                    win.first_tick = ev.tick;
                    win.attacker_lifetime = ev.attacker_lifetime;
                    win.victim_lifetime = ev.victim_lifetime;
                    win.move_id = ev.move_id;
                    win.move_hit_index = ev.move_hit_index;
                    win.phase = ev.confirmed_phase;
                    win.overlay_gen = ev.overlay_gen;
                    win.victim_active_hurt = false;
                    ledger->dedup_windows.push_back(win);
                }
                if (!ledger->has_last_tick_with_events || ev.tick > ledger->last_tick_with_events) {
                    ledger->last_tick_with_events = ev.tick;
                    ledger->has_last_tick_with_events = true;
                    ledger->next_seq_for_tick = ev.sequence + 1u;
                } else if (ev.tick == ledger->last_tick_with_events &&
                           ev.sequence + 1u > ledger->next_seq_for_tick) {
                    ledger->next_seq_for_tick = ev.sequence + 1u;
                }
            }
        }

        ++ledger->stats.checkpoint_restores;
        return true;
    } catch (...) {
        return fail_safe_reset();
    }
}

} /* extern "C" */
