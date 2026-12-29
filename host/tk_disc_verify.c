#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "tk_disc_verify.h"

#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* =========================================================================
 * Constants & Thrill Kill (USA) Full Uncensored [SLUS-00752] (1998-10-13)
 * ========================================================================= */

#define TK_TITLE_KEY               "tk-us-19981013-uncensored"
#define TK_EXPECTED_SERIAL         "SLUS-00752"
#define TK_EXPECTED_BOOT_EXE       "SLUS_007.52"
/* Authoritative C++ PSXRecomp runtime psxrecomp-toc-v1 (leadout=266299,
   Track 2 virtual PREGAP 00:02:00: pregap=125616, start=125766) */
#define TK_EXPECTED_TOC_FP         "26c072b61ea27ed27bc2ddfea7d9f9f7a901a37b072914d72a60249460d22222"
#define TK_EXPECTED_DISC_SHA256    "a1f3d4951f82341a44be0c15a3b394e614fa8b53027f7cdf2c61964c9b528eeb"
#define TK_EXPECTED_DISC_SHA1      "c8ab0902d4bb4a57da905370140362653c4abf27"
#define TK_EXPECTED_DISC_MD5       "f9f011d10d45fecd677d4b8e18bad952"
#define TK_EXPECTED_DISC_CRC32     0x3033a172u
#define TK_EXPECTED_T1_CRC32       0x76adbcd4u

#define TK_EXPECTED_TRACKS         14
#define TK_EXPECTED_STORED_SECTORS 266149u
#define TK_EXPECTED_LEADOUT_LBA    266299u
#define TK_RAW_SECTOR_SIZE         2352u
#define TK_USER_SECTOR_SIZE        2048u
#define TK_MODE2_USER_OFFSET       24u
#define TK_CHD_FRAME_SIZE          2448u
#define TK_CHD_TRACK_PADDING       4u
#define TK_EXPECTED_DISC_BYTES     ((uint64_t)TK_EXPECTED_STORED_SECTORS * (uint64_t)TK_RAW_SECTOR_SIZE)
#define TK_MAX_CUE_TRACKS          99
#define TK_MAX_CUE_FILES           128
#define TK_MAX_CUE_FILE_BYTES      (4u * 1024u * 1024u)
#define TK_STREAM_CHUNK_SECTORS    256u
#define TK_PROGRESS_STEP_BYTES     (4u * 1024u * 1024u)

static const uint8_t kCdSync[12] = {
    0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00
};

typedef enum TkTrackMode {
    TK_MODE_UNKNOWN = 0,
    TK_MODE_MODE2_2352,
    TK_MODE_AUDIO,
    TK_MODE_MODE1_2352,
    TK_MODE_MODE1_2048,
    TK_MODE_MODE2_2048,
    TK_MODE_MODE2_2336
} TkTrackMode;

typedef struct TkExpectedTrack {
    int number;
    TkTrackMode mode;
    uint32_t stored_frames;    /* frames stored in canonical game.bin (from INDEX 01 onward) */
    uint32_t total_frames;     /* logical disc frames = pregap_frames + stored_frames */
    uint32_t file_start_frame; /* stored sector offset in canonical single-BIN (INDEX 01) */
    uint32_t pregap_lba;       /* logical disc LBA of track start (including pregap) */
    uint32_t start_lba;        /* logical disc LBA of INDEX 01 */
    uint32_t pregap_frames;    /* virtual/silent pregap frames before INDEX 01 */
    const char *sha256;
    const char *sha1;
    const char *md5;
    uint32_t crc32;
} TkExpectedTrack;

static const TkExpectedTrack kExpectedTracks[TK_EXPECTED_TRACKS] = {
    { 1,  TK_MODE_MODE2_2352, 125616u, 125616u,      0u,      0u,      0u,   0u,
      "2582161b7e50a239dfc4b539dbdaa4f0e7a9b92bd6a3f1b81fec3b558c48fa22",
      "e41d20185515c802d903ca06043fd18a92cab501",
      "8579b97bc721cfbffba893a57953c3c1", 0x76adbcd4u },
    { 2,  TK_MODE_AUDIO,       10218u,  10368u, 125616u, 125616u, 125766u, 150u,
      "4adabd3cda420be1afd19e629a466426d2e560fb712426f891928e2401e6dfff",
      "13890d74715eed700f3bb3ce6ce59cb36605431e",
      "e6f6eeb3576d7040ef9bc1cf32061bc8", 0xdfb9ea5du },
    { 3,  TK_MODE_AUDIO,       11237u,  11237u, 135834u, 135984u, 135984u,   0u,
      "0f9720630562acb7c9411dfea4d74a1220f0389cf6e9b5db2d058ac43f1ba152",
      "0a2346df7a4ab782ba43b3642314b0e9251e3342",
      "2fbd79cd064c0666ef4b8975ebe9fd61", 0xf2f653a4u },
    { 4,  TK_MODE_AUDIO,        8261u,   8261u, 147071u, 147221u, 147221u,   0u,
      "43b391f360e4e66714e5011667b2b6f39668b374f9068aa613d6967af064bada",
      "34891958c8214f0442498f13fb6651d2cefec4c8",
      "2359a0c14720c25ed56603f71fcb351c", 0x9c96a195u },
    { 5,  TK_MODE_AUDIO,       10836u,  10836u, 155332u, 155482u, 155482u,   0u,
      "751aba47f5757d4c810404efdc701cca5f4c270917f8da9aea7c9934c1687c00",
      "384da906a8714cc109d8f6fa94ff3bc7268e2ddf",
      "d0838fe27d09008ec5dab3a89cba9871", 0xcc1e28b0u },
    { 6,  TK_MODE_AUDIO,       12032u,  12032u, 166168u, 166318u, 166318u,   0u,
      "0d84a9b5c35670956614320adbef79f0abe0903b9a30d1a36cef1344064e7249",
      "56c154bd5b8c5deea101cdfcb48845d717263d92",
      "83c1ba76e87c5d311646bbd8690b902a", 0x5eddd938u },
    { 7,  TK_MODE_AUDIO,       12292u,  12292u, 178200u, 178350u, 178350u,   0u,
      "0e8d37331c708be9e79e75b9440a9cca7e6dd2bf6ea5658e2150ba9174b54b65",
      "f049de18081fc48117b02ef3cab1321d890fafab",
      "07b3cbb01f39125791b8472efde29a63", 0xf01e3aeau },
    { 8,  TK_MODE_AUDIO,       13301u,  13301u, 190492u, 190642u, 190642u,   0u,
      "55f37f4f93418940d3d48f2e218a61efc021ebdfe7c7e129cf10856febe2305a",
      "7c5f794831abd3185665d6976693cc5344a6d653",
      "f5aaf204fa76c3a5221eed89301a0937", 0x96c4c78cu },
    { 9,  TK_MODE_AUDIO,       11593u,  11593u, 203793u, 203943u, 203943u,   0u,
      "4d3d563c2890e4d28e16ec677d8d7b9f11a20b99a1a7d2b68cdf2ad26cb304ae",
      "9042a8ad59232c58c8dd77a85c9451b7df84a138",
      "5996d839d0c6a123a589bd76762accac", 0x86ad0036u },
    { 10, TK_MODE_AUDIO,        9777u,   9777u, 215386u, 215536u, 215536u,   0u,
      "5e148bfe9f1716873102c4d470c41deba01ed7cd9b5383c9ba071f5704c093df",
      "f863f705e6c24f2c2aa6e76d7722aba46190f3ae",
      "b3dbe42af0a39e1b82c21dba11d78c71", 0xbeed0919u },
    { 11, TK_MODE_AUDIO,       13717u,  13717u, 225163u, 225313u, 225313u,   0u,
      "9586b5e2b87f3f1025d30e1769b0a1030c1bf84b659aae2e0f05b29f43892b23",
      "ef6f51880e50439b95ad24b3f2fa698c6867d345",
      "ac868c29dc047954459bd58e4ed4d409", 0x26dc224fu },
    { 12, TK_MODE_AUDIO,        3362u,   3362u, 238880u, 239030u, 239030u,   0u,
      "59de3aab1b0d653b6d7ebdda88d0b9382c05365ec41aca66d83ce989d9db42d4",
      "a85a84617a5e46f281e52824985b70d6f2325215",
      "a7abff4e2f4b53f0ed7657b227949e17", 0x9f6cd128u },
    { 13, TK_MODE_AUDIO,        4346u,   4346u, 242242u, 242392u, 242392u,   0u,
      "02dda5344bd163cc7f83f469845d4a4a9300b3883f3db04bd48e519d142d3295",
      "5cc51bab7825e5a5796cc8389baa97fa63b8ab61",
      "8bde54c6c269e3813b77997580a4b509", 0x48fa5a8du },
    { 14, TK_MODE_AUDIO,       19561u,  19561u, 246588u, 246738u, 246738u,   0u,
      "a3993fd9751d95a872fc97db83742a2e0ee0351c18da2fe2466efe45daffa635",
      "6990cd9105b790b2545b4262c051f6c099922947",
      "fc745001983482cf473c24e753005861", 0xc4ed6ac7u }
};

typedef struct TkExpectedIsoFile {
    const char *path;
    uint32_t lba;
    uint32_t size;
    const char *sha256;
    const char *sha1;
    bool is_psx_exe;
    uint32_t load_addr;
    uint32_t entry_pc;
    uint32_t payload_size;
    uint32_t gp;
    uint32_t sp;
    uint32_t sp_offset;
} TkExpectedIsoFile;

static const TkExpectedIsoFile kExpectedIsoFiles[] = {
    { "SYSTEM.CNF", 125034u, 68u,
      "78be375f841f8562f2a0705be4f33d9a47f084f44ab03dd410bed9cee7ef1abd",
      "658251310773bd915ce5ca25a2812a4343af2ec1",
      false, 0, 0, 0, 0, 0, 0 },
    { "SLUS_007.52", 125035u, 292864u,
      "1cbbcbfe17dc682d4a62bf3063164cc9fb1c629d77e91d7256f3b5b45c77b4e7",
      "e1b52feb6e7d6f649f1936d8e6ab250dbaae9a53",
      true, 0x801A0000u, 0x801B1F34u, 0x00047000u, 0x00000000u, 0x801FFFF0u, 0x00000000u },
    { "GAME.EXE", 125178u, 589824u,
      "b1d9bf906292b817287bd0ff2d9f3d3a4767b61f3c50e2ba4a7598001e27af31",
      "0b605d136b734e82bf699ca48f019f052d616da8",
      true, 0x80010000u, 0x800665E0u, 0x0008F800u, 0x00000000u, 0x801FFFF0u, 0x00000000u },
    { "PSXDATA/PRACTICE.BIN", 318u, 13800u,
      "229237f56a80e775c34e6a0b428726e90766b5b50a04443a0ecbcd08bfed3446",
      "2fd04b379bbf52d29403c3b1cca3dad673674e87",
      false, 0, 0, 0, 0, 0, 0 },
    { "PSXDATA/KILLS/APE/KAPE.BIN", 1435u, 22576u,
      "c6037f9a55abfb49f4b69c8472aa17f46b7827f6d70c9c46806a747ac0b1b4fc",
      "40e6311467d2025868dee944e8d42957f9598290",
      false, 0, 0, 0, 0, 0, 0 },
    { "PSXDATA/KILLS/CANIBAL/KCAN.BIN", 1478u, 9780u,
      "bfaa0f3f4de88137b6f57402a87311685ccef02bb2d83862a839c599ab04be11",
      "8e483ca48a70856457b240383abc76fbe7fd35d1",
      false, 0, 0, 0, 0, 0, 0 },
    { "PSXDATA/KILLS/CONTORT/KCNT.BIN", 1696u, 6860u,
      "33d951de68260302bcad5f064d0a1925326fb49a242ff5bb81a13720be4ae5e3",
      "d8a4a570b3678ff9ed75257ce7b60c34e41ca90d",
      false, 0, 0, 0, 0, 0, 0 },
    { "PSXDATA/KILLS/DEMON/KDMN.BIN", 1859u, 11948u,
      "63d6fca2b65e6e9abfae70c1ad004700b07da5dda4c607c6c725982ebae463b8",
      "491bce260d39ee7103fa805c256cfbc6ed5eff4f",
      false, 0, 0, 0, 0, 0, 0 },
    { "PSXDATA/KILLS/DOCTOR/KDOC.BIN", 925u, 17452u,
      "972ab222b4d36660c1ce10a1705c63a9def4e57f52cf778192eb707d3f28d922",
      "03d33dc14bebf595c2a7f9f43c820957cede4b03",
      false, 0, 0, 0, 0, 0, 0 },
    { "PSXDATA/KILLS/DOMINA/KDOM.BIN", 1234u, 14520u,
      "931738740dceb2630ea8d3cb3f9a6615a2276c98ecafbfcb6b6c65b7caf92ccb",
      "dc3df26c896837ca1332127a3c6850fa0c7cb300",
      false, 0, 0, 0, 0, 0, 0 },
    { "PSXDATA/KILLS/FIRE/KFIR.BIN", 2059u, 18160u,
      "7c714def40e62165a67e6da4ba1ca1909e8997486a695b04ae48d273b01efc42",
      "1d3d9f615a1439f570b04121e6453eb2a6d4a304",
      false, 0, 0, 0, 0, 0, 0 },
    { "PSXDATA/KILLS/HAFFHAFF/KHAF.BIN", 2244u, 16752u,
      "9bb2cc5e9ef98eb84abc334b8f775bba5445fcc60b587e9584edb92338a455a5",
      "109ab1691aab867a1bbca9a3993db9bc3e5d4ae9",
      false, 0, 0, 0, 0, 0, 0 },
    { "PSXDATA/KILLS/IMP/KIMP.BIN", 2376u, 8844u,
      "6e4536b1a6dd402311d42a765ac296212887e9c1c638b5b8d1e427ce48b78895",
      "fd6a6b45d4f58a0781c1d6003d19e179d9996228",
      false, 0, 0, 0, 0, 0, 0 },
    { "PSXDATA/KILLS/JESTER/KJES.BIN", 774u, 11952u,
      "21e75b0e0a5df4645a3e6b07252b65da5d06afcbcf79f88b07e541a1e4f14abc",
      "26ca4dbf6d3b6b9a5ebaaefc97dcb5e7e1a3975f",
      false, 0, 0, 0, 0, 0, 0 },
    { "PSXDATA/KILLS/TORTURE/KTOR.BIN", 557u, 18136u,
      "f371abb77835520b2771a4d0ce068199c0c5162cce4e289dd8a1425cea8b0491",
      "953f80399dde8de4ecc753cad9a6f72d0e338ce0",
      false, 0, 0, 0, 0, 0, 0 }
};

#define TK_EXPECTED_ISO_FILE_COUNT (sizeof(kExpectedIsoFiles) / sizeof(kExpectedIsoFiles[0]))

/* =========================================================================
 * Self-Contained Cryptographic & Checksum Primitives (SHA-256, SHA-1, MD5, CRC32)
 * ========================================================================= */

static inline uint32_t rotl32(uint32_t x, unsigned n) {
    return (x << n) | (x >> (32u - n));
}

static inline uint32_t rotr32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

static inline uint32_t load_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static inline void store_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static inline void store_be64(uint8_t *p, uint64_t v) {
    store_be32(p, (uint32_t)(v >> 32));
    store_be32(p + 4, (uint32_t)(v));
}

static inline uint32_t load_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void store_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static inline void store_le64(uint8_t *p, uint64_t v) {
    store_le32(p, (uint32_t)(v));
    store_le32(p + 4, (uint32_t)(v >> 32));
}

static void bytes_to_hex_lower(const uint8_t *in, size_t len, char *out) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; ++i) {
        out[i * 2]     = hex[in[i] >> 4];
        out[i * 2 + 1] = hex[in[i] & 0x0Fu];
    }
    out[len * 2] = '\0';
}

/* --- SHA-256 (FIPS 180-4) --- */

typedef struct TkSha256Ctx {
    uint32_t state[8];
    uint64_t total_bytes;
    uint8_t  buf[64];
    size_t   buf_len;
} TkSha256Ctx;

static const uint32_t kSha256K[64] = {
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

static void sha256_compress(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = load_be32(block + i * 4);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + kSha256K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;
        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

static void sha256_init(TkSha256Ctx *ctx) {
    ctx->state[0] = 0x6a09e667u; ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u; ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu; ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu; ctx->state[7] = 0x5be0cd19u;
    ctx->total_bytes = 0;
    ctx->buf_len = 0;
}

static void sha256_update(TkSha256Ctx *ctx, const uint8_t *data, size_t len) {
    if (!ctx || len == 0 || !data) return;
    ctx->total_bytes += len;
    if (ctx->buf_len > 0) {
        size_t take = 64u - ctx->buf_len;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->buf_len, data, take);
        ctx->buf_len += take;
        data += take;
        len -= take;
        if (ctx->buf_len == 64u) {
            sha256_compress(ctx->state, ctx->buf);
            ctx->buf_len = 0;
        }
    }
    while (len >= 64u) {
        sha256_compress(ctx->state, data);
        data += 64u;
        len -= 64u;
    }
    if (len > 0) {
        memcpy(ctx->buf, data, len);
        ctx->buf_len = len;
    }
}

static void sha256_final_hex(TkSha256Ctx *ctx, char out_hex[65]) {
    uint64_t total_bits = ctx->total_bytes * 8u;
    ctx->buf[ctx->buf_len++] = 0x80u;
    if (ctx->buf_len > 56u) {
        memset(ctx->buf + ctx->buf_len, 0, 64u - ctx->buf_len);
        sha256_compress(ctx->state, ctx->buf);
        ctx->buf_len = 0;
    }
    memset(ctx->buf + ctx->buf_len, 0, 56u - ctx->buf_len);
    store_be64(ctx->buf + 56, total_bits);
    sha256_compress(ctx->state, ctx->buf);
    uint8_t digest[32];
    for (int i = 0; i < 8; ++i) {
        store_be32(digest + i * 4, ctx->state[i]);
    }
    bytes_to_hex_lower(digest, 32, out_hex);
}

static void sha256_buffer_hex(const uint8_t *data, size_t len, char out_hex[65]) {
    TkSha256Ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, data, len);
    sha256_final_hex(&ctx, out_hex);
}

/* --- SHA-1 (FIPS 180-4) --- */

typedef struct TkSha1Ctx {
    uint32_t state[5];
    uint64_t total_bytes;
    uint8_t  buf[64];
    size_t   buf_len;
} TkSha1Ctx;

static void sha1_compress(uint32_t state[5], const uint8_t block[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
        w[i] = load_be32(block + i * 4);
    }
    for (int i = 16; i < 80; ++i) {
        w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (int i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999u;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        uint32_t temp = rotl32(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rotl32(b, 30); b = a; a = temp;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d; state[4] += e;
}

static void sha1_init(TkSha1Ctx *ctx) {
    ctx->state[0] = 0x67452301u;
    ctx->state[1] = 0xEFCDAB89u;
    ctx->state[2] = 0x98BADCFEu;
    ctx->state[3] = 0x10325476u;
    ctx->state[4] = 0xC3D2E1F0u;
    ctx->total_bytes = 0;
    ctx->buf_len = 0;
}

static void sha1_update(TkSha1Ctx *ctx, const uint8_t *data, size_t len) {
    if (!ctx || len == 0 || !data) return;
    ctx->total_bytes += len;
    if (ctx->buf_len > 0) {
        size_t take = 64u - ctx->buf_len;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->buf_len, data, take);
        ctx->buf_len += take;
        data += take;
        len -= take;
        if (ctx->buf_len == 64u) {
            sha1_compress(ctx->state, ctx->buf);
            ctx->buf_len = 0;
        }
    }
    while (len >= 64u) {
        sha1_compress(ctx->state, data);
        data += 64u;
        len -= 64u;
    }
    if (len > 0) {
        memcpy(ctx->buf, data, len);
        ctx->buf_len = len;
    }
}

static void sha1_final_hex(TkSha1Ctx *ctx, char out_hex[41]) {
    uint64_t total_bits = ctx->total_bytes * 8u;
    ctx->buf[ctx->buf_len++] = 0x80u;
    if (ctx->buf_len > 56u) {
        memset(ctx->buf + ctx->buf_len, 0, 64u - ctx->buf_len);
        sha1_compress(ctx->state, ctx->buf);
        ctx->buf_len = 0;
    }
    memset(ctx->buf + ctx->buf_len, 0, 56u - ctx->buf_len);
    store_be64(ctx->buf + 56, total_bits);
    sha1_compress(ctx->state, ctx->buf);
    uint8_t digest[20];
    for (int i = 0; i < 5; ++i) {
        store_be32(digest + i * 4, ctx->state[i]);
    }
    bytes_to_hex_lower(digest, 20, out_hex);
}

static void sha1_buffer_hex(const uint8_t *data, size_t len, char out_hex[41]) {
    TkSha1Ctx ctx;
    sha1_init(&ctx);
    sha1_update(&ctx, data, len);
    sha1_final_hex(&ctx, out_hex);
}

/* --- MD5 (RFC 1321) --- */

typedef struct TkMd5Ctx {
    uint32_t state[4];
    uint64_t total_bytes;
    uint8_t  buf[64];
    size_t   buf_len;
} TkMd5Ctx;

static const uint32_t kMd5K[64] = {
    0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu,
    0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u,
    0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu,
    0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u,
    0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau,
    0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
    0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu,
    0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au,
    0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu,
    0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u,
    0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u,
    0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
    0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u,
    0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
    0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u,
    0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u
};

static const unsigned kMd5Shift[64] = {
    7, 12, 17, 22,  7, 12, 17, 22,  7, 12, 17, 22,  7, 12, 17, 22,
    5,  9, 14, 20,  5,  9, 14, 20,  5,  9, 14, 20,  5,  9, 14, 20,
    4, 11, 16, 23,  4, 11, 16, 23,  4, 11, 16, 23,  4, 11, 16, 23,
    6, 10, 15, 21,  6, 10, 15, 21,  6, 10, 15, 21,  6, 10, 15, 21
};

static void md5_compress(uint32_t state[4], const uint8_t block[64]) {
    uint32_t m[16];
    for (int i = 0; i < 16; ++i) {
        m[i] = load_le32(block + i * 4);
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    for (unsigned i = 0; i < 64u; ++i) {
        uint32_t f, g;
        if (i < 16u) {
            f = (b & c) | ((~b) & d);
            g = i;
        } else if (i < 32u) {
            f = (d & b) | ((~d) & c);
            g = (5u * i + 1u) & 15u;
        } else if (i < 48u) {
            f = b ^ c ^ d;
            g = (3u * i + 5u) & 15u;
        } else {
            f = c ^ (b | (~d));
            g = (7u * i) & 15u;
        }
        uint32_t temp = d;
        d = c;
        c = b;
        b = b + rotl32(a + f + kMd5K[i] + m[g], kMd5Shift[i]);
        a = temp;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
}

static void md5_init(TkMd5Ctx *ctx) {
    ctx->state[0] = 0x67452301u;
    ctx->state[1] = 0xefcdab89u;
    ctx->state[2] = 0x98badcfeu;
    ctx->state[3] = 0x10325476u;
    ctx->total_bytes = 0;
    ctx->buf_len = 0;
}

static void md5_update(TkMd5Ctx *ctx, const uint8_t *data, size_t len) {
    if (!ctx || len == 0 || !data) return;
    ctx->total_bytes += len;
    if (ctx->buf_len > 0) {
        size_t take = 64u - ctx->buf_len;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->buf_len, data, take);
        ctx->buf_len += take;
        data += take;
        len -= take;
        if (ctx->buf_len == 64u) {
            md5_compress(ctx->state, ctx->buf);
            ctx->buf_len = 0;
        }
    }
    while (len >= 64u) {
        md5_compress(ctx->state, data);
        data += 64u;
        len -= 64u;
    }
    if (len > 0) {
        memcpy(ctx->buf, data, len);
        ctx->buf_len = len;
    }
}

static void md5_final_hex(TkMd5Ctx *ctx, char out_hex[33]) {
    uint64_t total_bits = ctx->total_bytes * 8u;
    ctx->buf[ctx->buf_len++] = 0x80u;
    if (ctx->buf_len > 56u) {
        memset(ctx->buf + ctx->buf_len, 0, 64u - ctx->buf_len);
        md5_compress(ctx->state, ctx->buf);
        ctx->buf_len = 0;
    }
    memset(ctx->buf + ctx->buf_len, 0, 56u - ctx->buf_len);
    store_le64(ctx->buf + 56, total_bits);
    md5_compress(ctx->state, ctx->buf);
    uint8_t digest[16];
    for (int i = 0; i < 4; ++i) {
        store_le32(digest + i * 4, ctx->state[i]);
    }
    bytes_to_hex_lower(digest, 16, out_hex);
}

/* --- CRC32 (IEEE 802.3 / zlib) --- */

static uint32_t g_crc32_table[256];
static volatile LONG g_crc32_ready = 0;

static void crc32_ensure_table(void) {
    if (InterlockedCompareExchange(&g_crc32_ready, 0, 0) == 2) return;
    if (InterlockedCompareExchange(&g_crc32_ready, 1, 0) == 0) {
        for (uint32_t i = 0; i < 256u; ++i) {
            uint32_t c = i;
            for (int b = 0; b < 8; ++b) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            g_crc32_table[i] = c;
        }
        InterlockedExchange(&g_crc32_ready, 2);
    } else {
        while (InterlockedCompareExchange(&g_crc32_ready, 0, 0) != 2) {
            Sleep(0);
        }
    }
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
    if (len == 0 || !data) return crc;
    crc32_ensure_table();
    for (size_t i = 0; i < len; ++i) {
        crc = g_crc32_table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

/* =========================================================================
 * String, Formatting & Result Helpers
 * ========================================================================= */

#if defined(__GNUC__) || defined(__clang__)
#define TK_PRINTF_ATTR(fmt_idx, arg_idx) __attribute__((format(printf, fmt_idx, arg_idx)))
#else
#define TK_PRINTF_ATTR(fmt_idx, arg_idx)
#endif

static void set_error_buf(char *buf, size_t cap, const char *fmt, ...) TK_PRINTF_ATTR(3, 4);
static void set_error_buf(char *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    buf[cap - 1] = '\0';
}

static void init_result(TkDiscVerifyResult *r) {
    memset(r, 0, sizeof(*r));
    r->status = TK_DISC_ERR_IO;
    snprintf(r->title_key, sizeof(r->title_key), "%s", TK_TITLE_KEY);
}

static TkDiscStatus fail_result(TkDiscVerifyResult *r, TkDiscStatus st, int track,
                                const char *fmt, ...) TK_PRINTF_ATTR(4, 5);
static TkDiscStatus fail_result(TkDiscVerifyResult *r, TkDiscStatus st, int track,
                                const char *fmt, ...) {
    r->status = st;
    r->failing_track = track;
    if (fmt) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(r->error_detail, sizeof(r->error_detail), fmt, ap);
        va_end(ap);
        r->error_detail[sizeof(r->error_detail) - 1] = '\0';
    }
    return st;
}

static char ascii_toupper_c(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

static char ascii_tolower_c(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static bool ascii_eq_ci_n(const char *a, size_t alen, const char *b, size_t blen) {
    if (alen != blen) return false;
    for (size_t i = 0; i < alen; ++i) {
        if (ascii_toupper_c(a[i]) != ascii_toupper_c(b[i])) return false;
    }
    return true;
}

static bool ascii_eq_ci(const char *a, const char *b) {
    return ascii_eq_ci_n(a, strlen(a), b, strlen(b));
}

static bool ascii_ends_with_ci(const char *s, const char *suffix) {
    size_t slen = strlen(s);
    size_t suflen = strlen(suffix);
    if (slen < suflen) return false;
    return ascii_eq_ci_n(s + slen - suflen, suflen, suffix, suflen);
}

static wchar_t *utf8_to_wide(const char *utf8) {
    if (!utf8) return NULL;
    int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, NULL, 0);
    if (needed <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)needed * sizeof(wchar_t));
    if (!w) return NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, w, needed) <= 0) {
        free(w);
        return NULL;
    }
    return w;
}

/* =========================================================================
 * Path Safety & Win32 File Helpers
 * ========================================================================= */

static bool is_url_like(const char *s) {
    if (!s) return false;
    /* Check scheme:// anywhere or known URI prefixes */
    const char *p = s;
    if (isalpha((unsigned char)p[0])) {
        size_t i = 1;
        while (p[i] && (isalnum((unsigned char)p[i]) || p[i] == '+' || p[i] == '-' || p[i] == '.')) {
            ++i;
        }
        if (p[i] == ':' && p[i + 1] == '/' && p[i + 2] == '/') {
            return true;
        }
        if (i >= 2 && p[i] == ':') {
            if (ascii_eq_ci_n(p, i, "file", 4) ||
                ascii_eq_ci_n(p, i, "http", 4) ||
                ascii_eq_ci_n(p, i, "https", 5) ||
                ascii_eq_ci_n(p, i, "ftp", 3) ||
                ascii_eq_ci_n(p, i, "smb", 3) ||
                ascii_eq_ci_n(p, i, "data", 4) ||
                ascii_eq_ci_n(p, i, "javascript", 10)) {
                return true;
            }
        }
    }
    if (strstr(s, "://") != NULL) return true;
    return false;
}

static bool is_reserved_dos_device_name(const char *comp, size_t len) {
    /* Strip trailing spaces and dots per Win32 path normalization rules */
    while (len > 0 && (comp[len - 1] == ' ' || comp[len - 1] == '.')) {
        --len;
    }
    if (len == 0) return false;
    /* Check prefix up to first dot (e.g. COM1.bin, NUL.cue) */
    size_t base_len = len;
    for (size_t i = 0; i < len; ++i) {
        if (comp[i] == '.') {
            base_len = i;
            break;
        }
    }
    /* Also strip trailing spaces before the dot */
    while (base_len > 0 && comp[base_len - 1] == ' ') {
        --base_len;
    }
    if (base_len == 3) {
        if (ascii_eq_ci_n(comp, 3, "CON", 3) ||
            ascii_eq_ci_n(comp, 3, "PRN", 3) ||
            ascii_eq_ci_n(comp, 3, "AUX", 3) ||
            ascii_eq_ci_n(comp, 3, "NUL", 3)) {
            return true;
        }
    } else if (base_len == 4) {
        if ((ascii_eq_ci_n(comp, 3, "COM", 3) || ascii_eq_ci_n(comp, 3, "LPT", 3)) &&
            comp[3] >= '0' && comp[3] <= '9') {
            return true;
        }
    } else if (base_len == 6) {
        if (ascii_eq_ci_n(comp, 6, "CONIN$", 6) ||
            ascii_eq_ci_n(comp, 6, "CLOCK$", 6)) {
            return true;
        }
    } else if (base_len == 7) {
        if (ascii_eq_ci_n(comp, 7, "CONOUT$", 7)) {
            return true;
        }
    }
    return false;
}

static bool validate_host_path_safe(const char *path, char *err_buf, size_t err_cap) {
    if (!path || path[0] == '\0') {
        set_error_buf(err_buf, err_cap, "Path is empty");
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)path; *p; ++p) {
        if (*p < 0x20u) {
            set_error_buf(err_buf, err_cap, "Path contains control characters");
            return false;
        }
    }
    if (is_url_like(path)) {
        set_error_buf(err_buf, err_cap, "URL paths are not allowed: %s", path);
        return false;
    }
    const char *p = path;
    /* Allow Win32 extended-length drive paths \\?\X:\..., but reject all other
       device/object-manager namespaces (\\.\, //./, //?/, \\?\GLOBALROOT, \\?\Volume, etc.) */
    if ((path[0] == '\\' || path[0] == '/') &&
        (path[1] == '\\' || path[1] == '/') &&
        (path[2] == '.' || path[2] == '?') &&
        (path[3] == '\\' || path[3] == '/')) {
        if (path[0] == '\\' && path[1] == '\\' && path[2] == '?' && path[3] == '\\' &&
            isalpha((unsigned char)path[4]) && path[5] == ':' &&
            (path[6] == '\\' || path[6] == '/')) {
            p = path + 6;
        } else {
            set_error_buf(err_buf, err_cap, "Windows device paths are not allowed: %s", path);
            return false;
        }
    } else if (isalpha((unsigned char)p[0]) && p[1] == ':') {
        /* Skip drive prefix if present (e.g. D:\) */
        p += 2;
    }
    /* Reject NTFS Alternate Data Streams (any ':' after optional drive prefix) */
    if (strchr(p, ':') != NULL) {
        set_error_buf(err_buf, err_cap, "NTFS alternate data streams or colons are not allowed in path: %s", path);
        return false;
    }
    /* Check every path component for reserved DOS device names */
    while (*p) {
        while (*p == '/' || *p == '\\') ++p;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != '/' && *p != '\\') ++p;
        size_t len = (size_t)(p - start);
        if (is_reserved_dos_device_name(start, len)) {
            set_error_buf(err_buf, err_cap, "Reserved Windows device name in path: %s", path);
            return false;
        }
    }
    return true;
}

static bool validate_cue_rel_path_safe(const char *rel, char *err_buf, size_t err_cap) {
    if (!rel || rel[0] == '\0') {
        set_error_buf(err_buf, err_cap, "CUE FILE entry has empty filename");
        return false;
    }
    if (is_url_like(rel)) {
        set_error_buf(err_buf, err_cap, "CUE FILE entry cannot be a URL: %s", rel);
        return false;
    }
    if (rel[0] == '/' || rel[0] == '\\') {
        set_error_buf(err_buf, err_cap, "CUE FILE entry cannot be an absolute or UNC/device path: %s", rel);
        return false;
    }
    size_t total_len = strlen(rel);
    if (rel[total_len - 1] == '/' || rel[total_len - 1] == '\\') {
        set_error_buf(err_buf, err_cap, "CUE FILE entry cannot end with a path separator: %s", rel);
        return false;
    }
    for (size_t i = 0; i < total_len; ++i) {
        unsigned char c = (unsigned char)rel[i];
        if (c < 0x20u) {
            set_error_buf(err_buf, err_cap, "CUE FILE entry contains control characters");
            return false;
        }
        if (c == ':') {
            set_error_buf(err_buf, err_cap, "CUE FILE entry cannot contain drive letters, streams, or URL schemes: %s", rel);
            return false;
        }
        if (c == '*' || c == '?' || c == '<' || c == '>' || c == '|') {
            set_error_buf(err_buf, err_cap, "CUE FILE entry contains invalid characters: %s", rel);
            return false;
        }
    }
    /* Inspect every component */
    const char *p = rel;
    bool has_file_comp = false;
    while (*p) {
        const char *start = p;
        while (*p && *p != '/' && *p != '\\') ++p;
        size_t len = (size_t)(p - start);
        if (len == 0) {
            set_error_buf(err_buf, err_cap, "CUE FILE entry contains empty path component: %s", rel);
            return false;
        }
        if (len == 2 && start[0] == '.' && start[1] == '.') {
            set_error_buf(err_buf, err_cap, "CUE FILE entry contains path traversal (..): %s", rel);
            return false;
        }
        /* Reject multi-dot components like "..." or ".. " */
        bool all_dots_spaces = true;
        for (size_t k = 0; k < len; ++k) {
            if (start[k] != '.' && start[k] != ' ') {
                all_dots_spaces = false;
                break;
            }
        }
        if (all_dots_spaces && !(len == 1 && start[0] == '.')) {
            set_error_buf(err_buf, err_cap, "CUE FILE entry contains unsafe dot path component: %s", rel);
            return false;
        }
        if (is_reserved_dos_device_name(start, len)) {
            set_error_buf(err_buf, err_cap, "CUE FILE entry references reserved Windows device name: %s", rel);
            return false;
        }
        if (!(len == 1 && start[0] == '.')) {
            has_file_comp = true;
        }
        if (*p) ++p;
    }
    if (!has_file_comp) {
        set_error_buf(err_buf, err_cap, "CUE FILE entry does not name a file: %s", rel);
        return false;
    }
    return true;
}

static wchar_t *get_final_path_for_handle(HANDLE h) {
    DWORD needed = GetFinalPathNameByHandleW(h, NULL, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (needed == 0) return NULL;
    wchar_t *buf = (wchar_t *)malloc(((size_t)needed + 1u) * sizeof(wchar_t));
    if (!buf) return NULL;
    DWORD written = GetFinalPathNameByHandleW(h, buf, needed + 1u, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (written == 0 || written > needed) {
        free(buf);
        return NULL;
    }
    buf[written] = L'\0';
    return buf;
}

static wchar_t *canonicalize_dir_w(const wchar_t *dir_w) {
    HANDLE h = CreateFileW(dir_w, FILE_READ_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    wchar_t *final_p = get_final_path_for_handle(h);
    CloseHandle(h);
    if (!final_p) return NULL;
    size_t len = wcslen(final_p);
    /* Strip trailing backslash unless it's a root like "\\?\C:\" */
    while (len > 1 && final_p[len - 1] == L'\\' && final_p[len - 2] != L':') {
        final_p[--len] = L'\0';
    }
    return final_p;
}

static bool path_is_strictly_inside_dir_w(const wchar_t *file_final, const wchar_t *dir_final) {
    size_t dir_len = wcslen(dir_final);
    size_t file_len = wcslen(file_final);
    if (dir_len == 0 || file_len <= dir_len) return false;
    if (CompareStringOrdinal(file_final, (int)dir_len, dir_final, (int)dir_len, TRUE) != CSTR_EQUAL) {
        return false;
    }
    if (dir_final[dir_len - 1] == L'\\') {
        return true;
    }
    return file_final[dir_len] == L'\\';
}

static wchar_t *join_path_w(const wchar_t *a, const wchar_t *b) {
    size_t alen = wcslen(a);
    size_t blen = wcslen(b);
    bool need_sep = (alen > 0 && a[alen - 1] != L'\\' && a[alen - 1] != L'/');
    size_t total = alen + (need_sep ? 1u : 0u) + blen + 1u;
    wchar_t *out = (wchar_t *)malloc(total * sizeof(wchar_t));
    if (!out) return NULL;
    memcpy(out, a, alen * sizeof(wchar_t));
    size_t pos = alen;
    if (need_sep) out[pos++] = L'\\';
    memcpy(out + pos, b, (blen + 1u) * sizeof(wchar_t));
    return out;
}

static wchar_t *get_full_path_w(const wchar_t *path_w) {
    DWORD needed = GetFullPathNameW(path_w, 0, NULL, NULL);
    if (needed == 0) return NULL;
    wchar_t *buf = (wchar_t *)malloc(((size_t)needed + 1u) * sizeof(wchar_t));
    if (!buf) return NULL;
    DWORD written = GetFullPathNameW(path_w, needed + 1u, buf, NULL);
    if (written == 0 || written > needed) {
        free(buf);
        return NULL;
    }
    buf[written] = L'\0';
    return buf;
}

static wchar_t *parent_dir_w(const wchar_t *full_path_w) {
    size_t len = wcslen(full_path_w);
    size_t slash = len;
    while (slash > 0 && full_path_w[slash - 1] != L'\\' && full_path_w[slash - 1] != L'/') {
        --slash;
    }
    if (slash == 0) return NULL;
    /* Keep trailing slash for drive root "C:\" */
    size_t keep = (slash >= 2 && full_path_w[slash - 2] == L':') ? slash : (slash - 1u);
    wchar_t *out = (wchar_t *)malloc((keep + 1u) * sizeof(wchar_t));
    if (!out) return NULL;
    memcpy(out, full_path_w, keep * sizeof(wchar_t));
    out[keep] = L'\0';
    return out;
}

static bool create_dirs_recursive_w(const wchar_t *dir_w) {
    DWORD attrs = GetFileAttributesW(dir_w);
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        return (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    wchar_t *parent = parent_dir_w(dir_w);
    if (parent && wcscmp(parent, dir_w) != 0) {
        bool ok = create_dirs_recursive_w(parent);
        free(parent);
        if (!ok) return false;
    } else {
        free(parent);
    }
    if (CreateDirectoryW(dir_w, NULL)) return true;
    DWORD err = GetLastError();
    if (err == ERROR_ALREADY_EXISTS) {
        attrs = GetFileAttributesW(dir_w);
        return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    return false;
}

/* Case-insensitive component lookup inside cur_dir_w (without escaping) */
static wchar_t *find_child_ci_w(const wchar_t *dir_w, const wchar_t *want_w, DWORD *out_attrs) {
    wchar_t *direct = join_path_w(dir_w, want_w);
    if (!direct) return NULL;
    DWORD attrs = GetFileAttributesW(direct);
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        if (out_attrs) *out_attrs = attrs;
        return direct;
    }
    free(direct);

    wchar_t *pattern = join_path_w(dir_w, L"*");
    if (!pattern) return NULL;
    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(pattern, &fd);
    free(pattern);
    if (hf == INVALID_HANDLE_VALUE) return NULL;

    wchar_t *found = NULL;
    do {
        if (CompareStringOrdinal(fd.cFileName, -1, want_w, -1, TRUE) == CSTR_EQUAL) {
            found = join_path_w(dir_w, fd.cFileName);
            if (out_attrs) *out_attrs = fd.dwFileAttributes;
            break;
        }
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
    return found;
}

static TkDiscStatus resolve_and_open_cue_file_safe(const wchar_t *cue_dir_w,
                                                   const wchar_t *cue_dir_final_w,
                                                   const char *rel_utf8,
                                                   HANDLE *out_handle,
                                                   uint64_t *out_size,
                                                   char *err_buf, size_t err_cap) {
    *out_handle = INVALID_HANDLE_VALUE;
    *out_size = 0;

    if (!validate_cue_rel_path_safe(rel_utf8, err_buf, err_cap)) {
        return TK_DISC_ERR_UNSAFE_PATH;
    }

    /* Walk components beneath cue_dir_w */
    wchar_t *cur_w = _wcsdup(cue_dir_w);
    if (!cur_w) {
        set_error_buf(err_buf, err_cap, "Out of memory");
        return TK_DISC_ERR_IO;
    }

    const char *p = rel_utf8;
    while (*p) {
        const char *start = p;
        while (*p && *p != '/' && *p != '\\') ++p;
        size_t clen = (size_t)(p - start);
        bool is_last = (*p == '\0');
        if (*p) ++p;

        if (clen == 1 && start[0] == '.') {
            continue;
        }

        char *comp_u8 = (char *)malloc(clen + 1u);
        if (!comp_u8) {
            free(cur_w);
            set_error_buf(err_buf, err_cap, "Out of memory");
            return TK_DISC_ERR_IO;
        }
        memcpy(comp_u8, start, clen);
        comp_u8[clen] = '\0';
        wchar_t *comp_w = utf8_to_wide(comp_u8);
        free(comp_u8);
        if (!comp_w) {
            free(cur_w);
            set_error_buf(err_buf, err_cap, "Invalid UTF-8 in CUE filename: %s", rel_utf8);
            return TK_DISC_ERR_UNSAFE_PATH;
        }

        DWORD attrs = INVALID_FILE_ATTRIBUTES;
        wchar_t *next_w = find_child_ci_w(cur_w, comp_w, &attrs);
        free(comp_w);
        free(cur_w);
        if (!next_w) {
            set_error_buf(err_buf, err_cap, "Missing track file referenced by CUE: %s", rel_utf8);
            return TK_DISC_ERR_MISSING_TRACK_FILE;
        }
        cur_w = next_w;

        if (!is_last) {
            if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
                free(cur_w);
                if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
                    set_error_buf(err_buf, err_cap, "Reparse point in CUE path: %s", rel_utf8);
                    return TK_DISC_ERR_UNSAFE_PATH;
                }
                set_error_buf(err_buf, err_cap, "Missing track directory in CUE path: %s", rel_utf8);
                return TK_DISC_ERR_MISSING_TRACK_FILE;
            }
            if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
                wchar_t *dir_final = canonicalize_dir_w(cur_w);
                if (!dir_final || !path_is_strictly_inside_dir_w(dir_final, cue_dir_final_w)) {
                    free(dir_final);
                    free(cur_w);
                    set_error_buf(err_buf, err_cap,
                                  "CUE directory symlink/junction escapes CUE directory: %s", rel_utf8);
                    return TK_DISC_ERR_UNSAFE_PATH;
                }
                free(dir_final);
            }
        } else {
            if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
                free(cur_w);
                if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
                    set_error_buf(err_buf, err_cap, "CUE FILE entry is a directory symlink/junction: %s", rel_utf8);
                    return TK_DISC_ERR_UNSAFE_PATH;
                }
                set_error_buf(err_buf, err_cap, "CUE FILE entry points to a directory: %s", rel_utf8);
                return TK_DISC_ERR_INVALID_FORMAT;
            }
            HANDLE h = CreateFileW(cur_w, GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            if (h == INVALID_HANDLE_VALUE) {
                DWORD gle = GetLastError();
                free(cur_w);
                if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
                    set_error_buf(err_buf, err_cap,
                                  "CUE FILE entry is an unreadable or escaping symlink/reparse point: %s", rel_utf8);
                    return TK_DISC_ERR_UNSAFE_PATH;
                }
                if (gle == ERROR_FILE_NOT_FOUND || gle == ERROR_PATH_NOT_FOUND) {
                    set_error_buf(err_buf, err_cap, "Missing track file referenced by CUE: %s", rel_utf8);
                    return TK_DISC_ERR_MISSING_TRACK_FILE;
                }
                set_error_buf(err_buf, err_cap, "Cannot open track file %s (Win32 error %lu)", rel_utf8, (unsigned long)gle);
                return TK_DISC_ERR_IO;
            }
            if (GetFileType(h) != FILE_TYPE_DISK) {
                CloseHandle(h);
                free(cur_w);
                set_error_buf(err_buf, err_cap, "CUE FILE entry is not a regular disk file: %s", rel_utf8);
                return TK_DISC_ERR_UNSAFE_PATH;
            }
            wchar_t *file_final = get_final_path_for_handle(h);
            if (!file_final || !path_is_strictly_inside_dir_w(file_final, cue_dir_final_w)) {
                free(file_final);
                CloseHandle(h);
                free(cur_w);
                set_error_buf(err_buf, err_cap,
                              "CUE FILE symlink/reparse point escapes CUE directory: %s", rel_utf8);
                return TK_DISC_ERR_UNSAFE_PATH;
            }
            free(file_final);
            LARGE_INTEGER sz;
            if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0) {
                CloseHandle(h);
                free(cur_w);
                set_error_buf(err_buf, err_cap, "Cannot query size of track file: %s", rel_utf8);
                return TK_DISC_ERR_IO;
            }
            free(cur_w);
            *out_handle = h;
            *out_size = (uint64_t)sz.QuadPart;
            return TK_DISC_OK;
        }
    }

    free(cur_w);
    set_error_buf(err_buf, err_cap, "Invalid CUE FILE path: %s", rel_utf8);
    return TK_DISC_ERR_UNSAFE_PATH;
}

static bool read_all_handle(HANDLE h, uint64_t offset, uint8_t *buf, size_t len) {
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(h, li, NULL, FILE_BEGIN)) return false;
    size_t done = 0;
    while (done < len) {
        DWORD chunk = (len - done > 0x40000000u) ? 0x40000000u : (DWORD)(len - done);
        DWORD got = 0;
        if (!ReadFile(h, buf + done, chunk, &got, NULL) || got == 0) return false;
        done += (size_t)got;
    }
    return true;
}

static bool write_all_handle(HANDLE h, const uint8_t *buf, size_t len) {
    size_t done = 0;
    while (done < len) {
        DWORD chunk = (len - done > 0x40000000u) ? 0x40000000u : (DWORD)(len - done);
        DWORD written = 0;
        if (!WriteFile(h, buf + done, chunk, &written, NULL) || written == 0) return false;
        done += (size_t)written;
    }
    return true;
}

/* =========================================================================
 * Dynamic libchdr Loader & ABI
 * ========================================================================= */

#define TK_CHD_OPEN_READ              1
#define TK_CHDERR_NONE                0
#define TK_CHDERR_INVALID_FILE        3
#define TK_CHDERR_INVALID_DATA        5
#define TK_CHDERR_FILE_NOT_FOUND      6
#define TK_CHDERR_REQUIRES_PARENT     7
#define TK_CHDERR_READ_ERROR          9
#define TK_CHDERR_INVALID_PARENT      12
#define TK_CHDERR_METADATA_NOT_FOUND  19
#define TK_CHDFLAGS_HAS_PARENT        0x00000001u

#define TK_CHD_TAG(a, b, c, d) \
    (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))
#define TK_CDROM_TRACK_METADATA_TAG   TK_CHD_TAG('C', 'H', 'T', 'R')
#define TK_CDROM_TRACK_METADATA2_TAG  TK_CHD_TAG('C', 'H', 'T', '2')

typedef struct TkChdHeader {
    uint32_t length;
    uint32_t version;
    uint32_t flags;
    uint32_t compression[4];
    uint32_t hunkbytes;
    uint32_t totalhunks;
    uint64_t logicalbytes;
    uint64_t metaoffset;
    uint64_t mapoffset;
    uint8_t  md5[16];
    uint8_t  parentmd5[16];
    uint8_t  sha1[20];
    uint8_t  rawsha1[20];
    uint8_t  parentsha1[20];
    uint32_t unitbytes;
    uint64_t unitcount;
    uint32_t hunkcount;
    uint32_t mapentrybytes;
    uint8_t *rawmap;
    uint32_t obsolete_cylinders;
    uint32_t obsolete_sectors;
    uint32_t obsolete_heads;
    uint32_t obsolete_hunksize;
} TkChdHeader;

typedef struct TkChdCoreCallbacks {
    uint64_t (*fsize)(void *argp);
    size_t   (*fread)(void *buf, size_t size, size_t count, void *argp);
    int      (*fclose)(void *argp);
    int      (*fseek)(void *argp, int64_t offset, int whence);
} TkChdCoreCallbacks;

typedef int  (*FnChdOpen)(const char *filename, int mode, void *parent, void **chd);
typedef int  (*FnChdOpenCallbacks)(const TkChdCoreCallbacks *cbs, const void *user_data,
                                   int mode, void *parent, void **chd);
typedef void (*FnChdClose)(void *chd);
typedef const TkChdHeader *(*FnChdGetHeader)(void *chd);
typedef int  (*FnChdGetMetadata)(void *chd, uint32_t searchtag, uint32_t searchindex,
                                 void *output, uint32_t outputlen, uint32_t *resultlen,
                                 uint32_t *resulttag, uint8_t *resultflags);
typedef int  (*FnChdRead)(void *chd, uint32_t hunknum, void *buffer);
typedef const char *(*FnChdErrorString)(int err);

typedef struct TkLibChdr {
    HMODULE            dll;
    FnChdOpen          chd_open;
    FnChdOpenCallbacks chd_open_callbacks;
    FnChdClose         chd_close;
    FnChdGetHeader     chd_get_header;
    FnChdGetMetadata   chd_get_metadata;
    FnChdRead          chd_read;
    FnChdErrorString   chd_error_string;
} TkLibChdr;

typedef struct TkWin32ChdIo {
    HANDLE   handle;
    uint64_t size;
} TkWin32ChdIo;

static uint64_t chd_cb_fsize(void *argp) {
    TkWin32ChdIo *io = (TkWin32ChdIo *)argp;
    return io ? io->size : (uint64_t)-1;
}

static size_t chd_cb_fread(void *buf, size_t size, size_t count, void *argp) {
    TkWin32ChdIo *io = (TkWin32ChdIo *)argp;
    if (!io || size == 0 || count == 0) return 0;
    if (count > SIZE_MAX / size) return 0;
    size_t total = size * count;
    uint8_t *dst = (uint8_t *)buf;
    size_t done = 0;
    while (done < total) {
        DWORD chunk = (total - done > 0x40000000u) ? 0x40000000u : (DWORD)(total - done);
        DWORD got = 0;
        if (!ReadFile(io->handle, dst + done, chunk, &got, NULL) || got == 0) break;
        done += (size_t)got;
    }
    return done / size;
}

static int chd_cb_fclose(void *argp) {
    /* Non-owning: caller owns and closes the Win32 HANDLE after chd_close(). */
    (void)argp;
    return 0;
}

static int chd_cb_fseek(void *argp, int64_t offset, int whence) {
    TkWin32ChdIo *io = (TkWin32ChdIo *)argp;
    if (!io) return -1;
    DWORD method;
    if (whence == SEEK_SET) method = FILE_BEGIN;
    else if (whence == SEEK_CUR) method = FILE_CURRENT;
    else if (whence == SEEK_END) method = FILE_END;
    else return -1;
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)offset;
    return SetFilePointerEx(io->handle, li, NULL, method) ? 0 : -1;
}

static const TkChdCoreCallbacks kWin32ChdCallbacks = {
    chd_cb_fsize,
    chd_cb_fread,
    chd_cb_fclose,
    chd_cb_fseek
};

static HMODULE try_load_dll_w(const wchar_t *path_w) {
    if (!path_w || !path_w[0]) return NULL;
    DWORD attrs = GetFileAttributesW(path_w);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return NULL;
    }
    HMODULE h = LoadLibraryExW(path_w, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) h = LoadLibraryW(path_w);
    return h;
}

static bool load_libchdr(const char *libchdr_dll_utf8, TkLibChdr *out,
                         char *err_buf, size_t err_cap) {
    memset(out, 0, sizeof(*out));
    HMODULE dll = NULL;

    if (libchdr_dll_utf8 && libchdr_dll_utf8[0] != '\0') {
        if (!validate_host_path_safe(libchdr_dll_utf8, err_buf, err_cap)) {
            return false;
        }
        wchar_t *w = utf8_to_wide(libchdr_dll_utf8);
        if (!w) {
            set_error_buf(err_buf, err_cap, "Invalid UTF-8 path for libchdr DLL");
            return false;
        }
        dll = try_load_dll_w(w);
        free(w);
        if (!dll) {
            set_error_buf(err_buf, err_cap, "Could not load libchdr DLL: %s", libchdr_dll_utf8);
            return false;
        }
    } else {
        /* 1. PSXRECOMP_LIBCHDR environment variable */
        DWORD env_len = GetEnvironmentVariableW(L"PSXRECOMP_LIBCHDR", NULL, 0);
        if (env_len > 0 && env_len < 32768u) {
            wchar_t *env_w = (wchar_t *)malloc((size_t)env_len * sizeof(wchar_t));
            if (env_w) {
                if (GetEnvironmentVariableW(L"PSXRECOMP_LIBCHDR", env_w, env_len) > 0) {
                    dll = try_load_dll_w(env_w);
                }
                free(env_w);
            }
        }
        /* 2. Next to current executable (never from disc directory!) */
        if (!dll) {
            wchar_t exe_path[MAX_PATH * 4];
            DWORD n = GetModuleFileNameW(NULL, exe_path, (DWORD)(sizeof(exe_path) / sizeof(exe_path[0])));
            if (n > 0 && n < (DWORD)(sizeof(exe_path) / sizeof(exe_path[0]))) {
                wchar_t *dir = parent_dir_w(exe_path);
                if (dir) {
                    wchar_t *cand = join_path_w(dir, L"libchdr.dll");
                    if (cand) {
                        dll = try_load_dll_w(cand);
                        free(cand);
                    }
                    free(dir);
                }
            }
        }
        if (!dll) {
            set_error_buf(err_buf, err_cap, "libchdr.dll not found (provide path or set PSXRECOMP_LIBCHDR)");
            return false;
        }
    }

    out->dll = dll;
    out->chd_open = (FnChdOpen)(void *)GetProcAddress(dll, "chd_open");
    out->chd_open_callbacks = (FnChdOpenCallbacks)(void *)GetProcAddress(dll, "chd_open_core_file_callbacks");
    out->chd_close = (FnChdClose)(void *)GetProcAddress(dll, "chd_close");
    out->chd_get_header = (FnChdGetHeader)(void *)GetProcAddress(dll, "chd_get_header");
    out->chd_get_metadata = (FnChdGetMetadata)(void *)GetProcAddress(dll, "chd_get_metadata");
    out->chd_read = (FnChdRead)(void *)GetProcAddress(dll, "chd_read");
    out->chd_error_string = (FnChdErrorString)(void *)GetProcAddress(dll, "chd_error_string");

    if (!out->chd_open || !out->chd_close || !out->chd_get_header ||
        !out->chd_get_metadata || !out->chd_read) {
        FreeLibrary(dll);
        memset(out, 0, sizeof(*out));
        set_error_buf(err_buf, err_cap, "Loaded libchdr DLL is missing required exports");
        return false;
    }
    return true;
}

static void unload_libchdr(TkLibChdr *lib) {
    if (lib && lib->dll) {
        FreeLibrary(lib->dll);
        memset(lib, 0, sizeof(*lib));
    }
}

static const char *chd_err_str(const TkLibChdr *lib, int err) {
    if (lib && lib->chd_error_string) {
        const char *s = lib->chd_error_string(err);
        if (s) return s;
    }
    return "libchdr error";
}

/* =========================================================================
 * Unified Disc Source Abstraction (CHD or Single/Multi-BIN CUE)
 * ========================================================================= */

typedef struct TkDiscTrack {
    int         number;
    TkTrackMode mode;
    uint32_t    total_frames;
    uint32_t    stored_frames;
    uint32_t    virtual_pregap;
    uint32_t    stored_pregap;
    uint32_t    postgap;
    uint32_t    pregap_lba;
    uint32_t    start_lba;
    /* Backing storage: */
    int         file_index;         /* CUE: index into files[] */
    uint32_t    file_sector_start;  /* CUE: first stored sector in file */
    uint64_t    chd_frame_start;    /* CHD: first stored frame in CHD */
} TkDiscTrack;

typedef struct TkCueFileSlot {
    char     name[512];
    HANDLE   handle;
    uint64_t size;
    int      first_track_num;
} TkCueFileSlot;

typedef struct TkDiscSource {
    bool          is_chd;
    /* Track table */
    TkDiscTrack   tracks[TK_MAX_CUE_TRACKS];
    int           track_count;
    uint32_t      leadout_lba;
    /* CUE backing files */
    TkCueFileSlot files[TK_MAX_CUE_FILES];
    int           file_count;
    /* CHD state */
    TkLibChdr     chd_lib;
    TkWin32ChdIo  chd_io;
    void         *chd_handle;
    uint32_t      chd_hunk_bytes;
    uint32_t      chd_frames_per_hunk;
    uint32_t      chd_total_hunks;
    uint8_t      *chd_hunk_buf;
    uint32_t      chd_cached_hunk;
} TkDiscSource;

static void disc_source_init(TkDiscSource *src) {
    memset(src, 0, sizeof(*src));
    src->chd_io.handle = INVALID_HANDLE_VALUE;
    src->chd_cached_hunk = UINT32_MAX;
    for (int i = 0; i < TK_MAX_CUE_FILES; ++i) {
        src->files[i].handle = INVALID_HANDLE_VALUE;
    }
}

static void disc_source_close(TkDiscSource *src) {
    if (!src) return;
    if (src->chd_handle && src->chd_lib.chd_close) {
        src->chd_lib.chd_close(src->chd_handle);
        src->chd_handle = NULL;
    }
    if (src->chd_io.handle != INVALID_HANDLE_VALUE) {
        CloseHandle(src->chd_io.handle);
        src->chd_io.handle = INVALID_HANDLE_VALUE;
    }
    free(src->chd_hunk_buf);
    src->chd_hunk_buf = NULL;
    unload_libchdr(&src->chd_lib);

    for (int i = 0; i < src->file_count; ++i) {
        if (src->files[i].handle != INVALID_HANDLE_VALUE) {
            CloseHandle(src->files[i].handle);
            src->files[i].handle = INVALID_HANDLE_VALUE;
        }
    }
    src->file_count = 0;
    src->track_count = 0;
}

static const char *track_mode_name(TkTrackMode m) {
    switch (m) {
        case TK_MODE_MODE2_2352: return "MODE2/2352";
        case TK_MODE_AUDIO:      return "AUDIO";
        case TK_MODE_MODE1_2352: return "MODE1/2352";
        case TK_MODE_MODE1_2048: return "MODE1/2048";
        case TK_MODE_MODE2_2048: return "MODE2/2048";
        case TK_MODE_MODE2_2336: return "MODE2/2336";
        default:                 return "UNKNOWN";
    }
}

static TkTrackMode parse_cue_track_mode(const char *s) {
    if (ascii_eq_ci(s, "MODE2/2352")) return TK_MODE_MODE2_2352;
    if (ascii_eq_ci(s, "AUDIO"))      return TK_MODE_AUDIO;
    if (ascii_eq_ci(s, "MODE1/2352")) return TK_MODE_MODE1_2352;
    if (ascii_eq_ci(s, "MODE1/2048")) return TK_MODE_MODE1_2048;
    if (ascii_eq_ci(s, "MODE2/2048")) return TK_MODE_MODE2_2048;
    if (ascii_eq_ci(s, "MODE2/2336")) return TK_MODE_MODE2_2336;
    return TK_MODE_UNKNOWN;
}

static TkTrackMode parse_chd_track_mode(const char *s) {
    if (ascii_eq_ci(s, "MODE2_RAW"))   return TK_MODE_MODE2_2352;
    if (ascii_eq_ci(s, "AUDIO"))       return TK_MODE_AUDIO;
    if (ascii_eq_ci(s, "MODE1_RAW"))   return TK_MODE_MODE1_2352;
    if (ascii_eq_ci(s, "MODE1"))       return TK_MODE_MODE1_2048;
    if (ascii_eq_ci(s, "MODE2_FORM1")) return TK_MODE_MODE2_2048;
    if (ascii_eq_ci(s, "MODE2"))       return TK_MODE_MODE2_2336;
    return TK_MODE_UNKNOWN;
}

/* Read one raw 2352-byte sector from a specific track (0-based sector offset within track).
   Handles CHD audio big-endian -> raw BIN little-endian byte-swap ONCE; never swaps CUE audio. */
static TkDiscStatus disc_source_read_track_sector(TkDiscSource *src,
                                                  const TkDiscTrack *tr,
                                                  uint32_t sector_in_track,
                                                  uint8_t out_2352[TK_RAW_SECTOR_SIZE],
                                                  char *err_buf, size_t err_cap) {
    if (sector_in_track >= tr->total_frames) {
        set_error_buf(err_buf, err_cap, "Sector %u out of range for track %d (%u frames)",
                      sector_in_track, tr->number, tr->total_frames);
        return TK_DISC_ERR_IO;
    }
    /* Virtual pregap or postgap => digital silence */
    if (sector_in_track < tr->virtual_pregap ||
        sector_in_track >= tr->virtual_pregap + tr->stored_frames) {
        memset(out_2352, 0, TK_RAW_SECTOR_SIZE);
        return TK_DISC_OK;
    }
    uint32_t stored_off = sector_in_track - tr->virtual_pregap;

    if (src->is_chd) {
        uint64_t chd_frame = tr->chd_frame_start + (uint64_t)stored_off;
        uint64_t hunk64 = chd_frame / src->chd_frames_per_hunk;
        if (hunk64 >= src->chd_total_hunks) {
            set_error_buf(err_buf, err_cap, "CHD frame %llu exceeds total hunks",
                          (unsigned long long)chd_frame);
            return TK_DISC_ERR_INVALID_FORMAT;
        }
        uint32_t hunk_idx = (uint32_t)hunk64;
        uint32_t frame_in_hunk = (uint32_t)(chd_frame % src->chd_frames_per_hunk);
        if (hunk_idx != src->chd_cached_hunk) {
            int err = src->chd_lib.chd_read(src->chd_handle, hunk_idx, src->chd_hunk_buf);
            if (err != TK_CHDERR_NONE) {
                src->chd_cached_hunk = UINT32_MAX;
                set_error_buf(err_buf, err_cap, "CHD hunk %u decode failed: %s",
                              hunk_idx, chd_err_str(&src->chd_lib, err));
                return (err == TK_CHDERR_REQUIRES_PARENT) ? TK_DISC_ERR_MISSING_PARENT_CHD
                                                          : TK_DISC_ERR_INVALID_FORMAT;
            }
            src->chd_cached_hunk = hunk_idx;
        }
        const uint8_t *frame_ptr = src->chd_hunk_buf + (size_t)frame_in_hunk * TK_CHD_FRAME_SIZE;
        memcpy(out_2352, frame_ptr, TK_RAW_SECTOR_SIZE);
        /* CHD stores CD-DA audio as big-endian 16-bit PCM; convert ONCE to raw BIN little-endian */
        if (tr->mode == TK_MODE_AUDIO) {
            for (size_t i = 0; i < TK_RAW_SECTOR_SIZE; i += 2) {
                uint8_t tmp = out_2352[i];
                out_2352[i] = out_2352[i + 1];
                out_2352[i + 1] = tmp;
            }
        }
        return TK_DISC_OK;
    }

    /* CUE/BIN: read raw 2352-byte sector directly — NEVER byte-swap CUE audio! */
    if (tr->file_index < 0 || tr->file_index >= src->file_count) {
        set_error_buf(err_buf, err_cap, "Invalid file index for track %d", tr->number);
        return TK_DISC_ERR_IO;
    }
    uint64_t byte_off = ((uint64_t)tr->file_sector_start + (uint64_t)stored_off) * TK_RAW_SECTOR_SIZE;
    if (!read_all_handle(src->files[tr->file_index].handle, byte_off, out_2352, TK_RAW_SECTOR_SIZE)) {
        set_error_buf(err_buf, err_cap, "Short read on track %d at sector %u", tr->number, sector_in_track);
        return TK_DISC_ERR_IO;
    }
    return TK_DISC_OK;
}

/* =========================================================================
 * Open CHD Input
 * ========================================================================= */

static bool bytes_all_zero(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != 0) return false;
    }
    return true;
}

static TkDiscStatus open_chd_source(const char *input_path_utf8,
                                    const char *libchdr_dll_utf8,
                                    TkDiscSource *src,
                                    TkDiscVerifyResult *res) {
    wchar_t *path_w = utf8_to_wide(input_path_utf8);
    if (!path_w) {
        return fail_result(res, TK_DISC_ERR_UNSAFE_PATH, 0, "Invalid UTF-8 input path");
    }

    DWORD attrs = GetFileAttributesW(path_w);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        free(path_w);
        return fail_result(res, TK_DISC_ERR_IO, 0, "CHD file not found: %s", input_path_utf8);
    }
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
        free(path_w);
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0, "Input path is a directory, not a CHD file");
    }

    HANDLE h = CreateFileW(path_w, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD gle = GetLastError();
        free(path_w);
        return fail_result(res, TK_DISC_ERR_IO, 0, "Cannot open CHD file (Win32 error %lu)", (unsigned long)gle);
    }
    if (GetFileType(h) != FILE_TYPE_DISK) {
        CloseHandle(h);
        free(path_w);
        return fail_result(res, TK_DISC_ERR_UNSAFE_PATH, 0, "CHD input is not a regular disk file");
    }

    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(h, &fsz) || fsz.QuadPart < 8) {
        CloseHandle(h);
        free(path_w);
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0, "CHD file is empty or truncated");
    }

    uint8_t magic[8] = {0};
    if (!read_all_handle(h, 0, magic, sizeof(magic)) || memcmp(magic, "MComprHD", 8) != 0) {
        CloseHandle(h);
        free(path_w);
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0, "File does not have a valid MComprHD CHD header");
    }
    LARGE_INTEGER zero;
    zero.QuadPart = 0;
    SetFilePointerEx(h, zero, NULL, FILE_BEGIN);

    if (!load_libchdr(libchdr_dll_utf8, &src->chd_lib, res->error_detail, sizeof(res->error_detail))) {
        CloseHandle(h);
        free(path_w);
        res->status = TK_DISC_ERR_LIBCHDR_MISSING;
        res->failing_track = 0;
        return TK_DISC_ERR_LIBCHDR_MISSING;
    }

    src->is_chd = true;
    src->chd_io.handle = h;
    src->chd_io.size = (uint64_t)fsz.QuadPart;

    int err = TK_CHDERR_INVALID_FILE;
    if (src->chd_lib.chd_open_callbacks) {
        err = src->chd_lib.chd_open_callbacks(&kWin32ChdCallbacks, &src->chd_io,
                                              TK_CHD_OPEN_READ, NULL, &src->chd_handle);
    } else {
        /* Fallback for older libchdr DLLs without callbacks: try ANSI or 8.3 short path */
        wchar_t short_w[MAX_PATH * 4];
        const wchar_t *use_w = path_w;
        DWORD sn = GetShortPathNameW(path_w, short_w, (DWORD)(sizeof(short_w) / sizeof(short_w[0])));
        if (sn > 0 && sn < (DWORD)(sizeof(short_w) / sizeof(short_w[0]))) {
            use_w = short_w;
        }
        int acp_len = WideCharToMultiByte(CP_ACP, 0, use_w, -1, NULL, 0, NULL, NULL);
        char *acp = acp_len > 0 ? (char *)malloc((size_t)acp_len) : NULL;
        if (acp) {
            WideCharToMultiByte(CP_ACP, 0, use_w, -1, acp, acp_len, NULL, NULL);
            err = src->chd_lib.chd_open(acp, TK_CHD_OPEN_READ, NULL, &src->chd_handle);
            free(acp);
        }
    }
    free(path_w);

    if (err != TK_CHDERR_NONE || !src->chd_handle) {
        if (err == TK_CHDERR_REQUIRES_PARENT || err == TK_CHDERR_INVALID_PARENT) {
            return fail_result(res, TK_DISC_ERR_MISSING_PARENT_CHD, 0,
                               "CHD requires a parent image (%s)", chd_err_str(&src->chd_lib, err));
        }
        if (err == TK_CHDERR_FILE_NOT_FOUND) {
            return fail_result(res, TK_DISC_ERR_IO, 0,
                               "CHD could not be opened (%s)", chd_err_str(&src->chd_lib, err));
        }
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0,
                           "Invalid or corrupt CHD image (%s)", chd_err_str(&src->chd_lib, err));
    }

    const TkChdHeader *hdr = src->chd_lib.chd_get_header(src->chd_handle);
    if (!hdr) {
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0, "libchdr returned NULL CHD header");
    }

    /* Double-check parent requirement */
    if ((hdr->version < 5u && (hdr->flags & TK_CHDFLAGS_HAS_PARENT)) ||
        (hdr->version >= 5u && !bytes_all_zero(hdr->parentsha1, 20))) {
        return fail_result(res, TK_DISC_ERR_MISSING_PARENT_CHD, 0,
                           "CHD references a parent image; delta CHDs are not supported");
    }

    if (hdr->hunkbytes == 0 || hdr->hunkbytes > 16u * 1024u * 1024u ||
        (hdr->hunkbytes % TK_CHD_FRAME_SIZE) != 0) {
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0,
                           "CHD hunk size %u is not a valid multiple of %u-byte CD frames",
                           hdr->hunkbytes, TK_CHD_FRAME_SIZE);
    }
    if (hdr->version >= 5u && hdr->unitbytes != TK_CHD_FRAME_SIZE) {
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0,
                           "CHD v5 unit size %u is not %u bytes (not a raw CD CHD)",
                           hdr->unitbytes, TK_CHD_FRAME_SIZE);
    }

    src->chd_hunk_bytes = hdr->hunkbytes;
    src->chd_frames_per_hunk = hdr->hunkbytes / TK_CHD_FRAME_SIZE;
    src->chd_total_hunks = hdr->totalhunks;
    src->chd_hunk_buf = (uint8_t *)malloc(src->chd_hunk_bytes);
    if (!src->chd_hunk_buf) {
        return fail_result(res, TK_DISC_ERR_IO, 0, "Out of memory allocating CHD hunk buffer");
    }

    /* Parse CD track metadata (CHT2 first, fallback CHTR) */
    uint32_t disc_lba = 0;
    uint64_t chd_frame = 0;
    for (uint32_t idx = 0; idx < TK_MAX_CUE_TRACKS; ++idx) {
        char meta[256];
        memset(meta, 0, sizeof(meta));
        uint32_t meta_len = 0;
        int number = 0, frames = 0, pregap = 0, postgap = 0;
        char type[64] = {0}, subtype[64] = {0}, pgtype[64] = {0}, pgsub[64] = {0};

        int merr = src->chd_lib.chd_get_metadata(
            src->chd_handle, TK_CDROM_TRACK_METADATA2_TAG, idx,
            meta, (uint32_t)(sizeof(meta) - 1u), &meta_len, NULL, NULL);
        bool is_v2 = (merr == TK_CHDERR_NONE);
        if (is_v2) {
            if (meta_len >= sizeof(meta)) meta_len = (uint32_t)(sizeof(meta) - 1u);
            meta[meta_len] = '\0';
            if (sscanf(meta,
                       "TRACK:%d TYPE:%63s SUBTYPE:%63s FRAMES:%d "
                       "PREGAP:%d PGTYPE:%63s PGSUB:%63s POSTGAP:%d",
                       &number, type, subtype, &frames, &pregap,
                       pgtype, pgsub, &postgap) != 8) {
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, (int)idx + 1,
                                   "Malformed CHD CHT2 metadata for track %u", idx + 1u);
            }
        } else {
            merr = src->chd_lib.chd_get_metadata(
                src->chd_handle, TK_CDROM_TRACK_METADATA_TAG, idx,
                meta, (uint32_t)(sizeof(meta) - 1u), &meta_len, NULL, NULL);
            if (merr == TK_CHDERR_METADATA_NOT_FOUND) {
                break;
            }
            if (merr != TK_CHDERR_NONE) {
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, (int)idx + 1,
                                   "CHD track metadata read failed (%s)",
                                   chd_err_str(&src->chd_lib, merr));
            }
            if (meta_len >= sizeof(meta)) meta_len = (uint32_t)(sizeof(meta) - 1u);
            meta[meta_len] = '\0';
            if (sscanf(meta, "TRACK:%d TYPE:%63s SUBTYPE:%63s FRAMES:%d",
                       &number, type, subtype, &frames) != 4) {
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, (int)idx + 1,
                                   "Malformed CHD CHTR metadata for track %u", idx + 1u);
            }
        }

        if (number != (int)idx + 1 || frames <= 0 || pregap < 0 || postgap < 0) {
            return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, (int)idx + 1,
                               "Invalid CHD track metadata values for track %u", idx + 1u);
        }

        bool pregap_stored = is_v2 && pregap > 0 && (pgtype[0] == 'V' || pgtype[0] == 'v');
        uint32_t stored_pg = pregap_stored ? ((uint32_t)pregap < (uint32_t)frames ? (uint32_t)pregap : (uint32_t)frames) : 0u;
        uint32_t virt_pg   = (!pregap_stored && pregap > 0) ? (uint32_t)pregap : 0u;
        uint32_t post_g    = (uint32_t)postgap;

        if ((uint64_t)disc_lba + (uint64_t)virt_pg + (uint64_t)frames + (uint64_t)post_g > UINT32_MAX) {
            return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, number, "CHD track LBA overflow");
        }

        TkDiscTrack *tr = &src->tracks[src->track_count++];
        memset(tr, 0, sizeof(*tr));
        tr->number = number;
        tr->mode = parse_chd_track_mode(type);
        tr->stored_frames = (uint32_t)frames;
        tr->virtual_pregap = virt_pg;
        tr->stored_pregap = stored_pg;
        tr->postgap = post_g;
        tr->total_frames = virt_pg + (uint32_t)frames + post_g;
        tr->pregap_lba = disc_lba;
        tr->start_lba = disc_lba + virt_pg + stored_pg;
        tr->file_index = -1;
        tr->chd_frame_start = chd_frame;

        disc_lba += tr->total_frames;
        chd_frame += (uint64_t)frames;
        chd_frame = (chd_frame + (TK_CHD_TRACK_PADDING - 1u)) & ~(uint64_t)(TK_CHD_TRACK_PADDING - 1u);
    }

    if (src->track_count == 0) {
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0, "CHD contains no CD track metadata");
    }

    src->leadout_lba = disc_lba;

    /* Bounds check: last stored frame must fit inside CHD hunks */
    const TkDiscTrack *last = &src->tracks[src->track_count - 1];
    uint64_t needed_frames = last->chd_frame_start + (uint64_t)last->stored_frames;
    uint64_t avail_frames = (uint64_t)src->chd_total_hunks * (uint64_t)src->chd_frames_per_hunk;
    if (needed_frames > avail_frames) {
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, last->number,
                           "CHD image truncated: needs %llu frames, has %llu",
                           (unsigned long long)needed_frames, (unsigned long long)avail_frames);
    }

    return TK_DISC_OK;
}

/* =========================================================================
 * Open & Safely Parse CUE Input (Single-BIN and Multi-BIN)
 * ========================================================================= */

typedef struct TkParsedCueTrack {
    int         number;
    TkTrackMode mode;
    int         file_index;
    bool        has_index00;
    uint32_t    index00;
    bool        has_index01;
    uint32_t    index01;
    uint32_t    pregap;
    uint32_t    postgap;
} TkParsedCueTrack;

static bool parse_msf(const char *s, uint32_t *out_frames) {
    unsigned mm = 0, ss = 0, ff = 0;
    char extra = 0;
    if (sscanf(s, "%u:%u:%u%c", &mm, &ss, &ff, &extra) != 3) return false;
    if (ss >= 60u || ff >= 75u) return false;
    uint64_t total = ((uint64_t)mm * 60u + (uint64_t)ss) * 75u + (uint64_t)ff;
    if (total > UINT32_MAX) return false;
    *out_frames = (uint32_t)total;
    return true;
}

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t') ++p;
    return p;
}

static bool read_token(const char **pp, char *out, size_t out_cap) {
    if (!pp || !*pp || !out || out_cap == 0) return false;
    const char *p = skip_ws(*pp);
    if (!*p) return false;
    size_t len = 0;
    while (*p && *p != ' ' && *p != '\t') {
        if (len + 1u >= out_cap) {
            out[0] = '\0';
            return false;
        }
        out[len++] = *p;
        ++p;
    }
    out[len] = '\0';
    *pp = p;
    return len > 0;
}

static bool parse_cue_file_directive(const char *args, char *out_name, size_t name_cap,
                                     char *out_type, size_t type_cap) {
    const char *p = skip_ws(args);
    if (!*p) return false;
    if (*p == '"') {
        ++p;
        const char *q = strchr(p, '"');
        if (!q || q == p) return false;
        size_t len = (size_t)(q - p);
        if (len >= name_cap) return false;
        memcpy(out_name, p, len);
        out_name[len] = '\0';
        p = q + 1;
    } else {
        if (!read_token(&p, out_name, name_cap)) return false;
    }
    if (!read_token(&p, out_type, type_cap)) return false;
    return true;
}

static TkDiscStatus open_cue_source(const char *input_path_utf8,
                                    TkDiscSource *src,
                                    TkDiscVerifyResult *res) {
    wchar_t *path_w = utf8_to_wide(input_path_utf8);
    if (!path_w) {
        return fail_result(res, TK_DISC_ERR_UNSAFE_PATH, 0, "Invalid UTF-8 CUE path");
    }

    wchar_t *full_cue_w = get_full_path_w(path_w);
    free(path_w);
    if (!full_cue_w) {
        return fail_result(res, TK_DISC_ERR_IO, 0, "Cannot resolve CUE path");
    }

    DWORD attrs = GetFileAttributesW(full_cue_w);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        free(full_cue_w);
        return fail_result(res, TK_DISC_ERR_IO, 0, "CUE file not found: %s", input_path_utf8);
    }
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
        free(full_cue_w);
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0, "Input path is a directory, not a CUE file");
    }

    wchar_t *cue_dir_w = parent_dir_w(full_cue_w);
    if (!cue_dir_w) {
        free(full_cue_w);
        return fail_result(res, TK_DISC_ERR_IO, 0, "Cannot determine CUE parent directory");
    }
    wchar_t *cue_dir_final_w = canonicalize_dir_w(cue_dir_w);
    if (!cue_dir_final_w) {
        free(cue_dir_w);
        free(full_cue_w);
        return fail_result(res, TK_DISC_ERR_IO, 0, "Cannot canonicalize CUE parent directory");
    }

    HANDLE hcue = CreateFileW(full_cue_w, GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(full_cue_w);
    if (hcue == INVALID_HANDLE_VALUE) {
        DWORD gle = GetLastError();
        free(cue_dir_final_w);
        free(cue_dir_w);
        return fail_result(res, TK_DISC_ERR_IO, 0, "Cannot open CUE file (Win32 error %lu)", (unsigned long)gle);
    }
    if (GetFileType(hcue) != FILE_TYPE_DISK) {
        CloseHandle(hcue);
        free(cue_dir_final_w);
        free(cue_dir_w);
        return fail_result(res, TK_DISC_ERR_UNSAFE_PATH, 0, "CUE input is not a regular disk file");
    }

    LARGE_INTEGER cue_sz;
    if (!GetFileSizeEx(hcue, &cue_sz) || cue_sz.QuadPart <= 0 ||
        (uint64_t)cue_sz.QuadPart > TK_MAX_CUE_FILE_BYTES) {
        CloseHandle(hcue);
        free(cue_dir_final_w);
        free(cue_dir_w);
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0, "CUE file is empty or exceeds size limit");
    }

    size_t text_len = (size_t)cue_sz.QuadPart;
    char *text = (char *)malloc(text_len + 1u);
    if (!text) {
        CloseHandle(hcue);
        free(cue_dir_final_w);
        free(cue_dir_w);
        return fail_result(res, TK_DISC_ERR_IO, 0, "Out of memory reading CUE file");
    }
    bool read_ok = read_all_handle(hcue, 0, (uint8_t *)text, text_len);
    CloseHandle(hcue);
    if (!read_ok) {
        free(text);
        free(cue_dir_final_w);
        free(cue_dir_w);
        return fail_result(res, TK_DISC_ERR_IO, 0, "Failed reading CUE file");
    }
    text[text_len] = '\0';

    /* Reject embedded NUL bytes in CUE */
    if (memchr(text, '\0', text_len) != NULL) {
        free(text);
        free(cue_dir_final_w);
        free(cue_dir_w);
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0, "CUE file contains binary NUL bytes");
    }

    /* Strip UTF-8 BOM if present */
    char *cursor = text;
    if (text_len >= 3u && (unsigned char)cursor[0] == 0xEFu &&
        (unsigned char)cursor[1] == 0xBBu && (unsigned char)cursor[2] == 0xBFu) {
        cursor += 3;
    }

    /* Pass 1: Parse CUE syntax & lexically validate all FILE paths */
    TkParsedCueTrack parsed[TK_MAX_CUE_TRACKS];
    memset(parsed, 0, sizeof(parsed));
    int parsed_count = 0;
    int cur_file_idx = -1;
    int cur_track_idx = -1;
    int line_no = 0;

    while (*cursor) {
        ++line_no;
        char *line = cursor;
        char *eol = line;
        while (*eol && *eol != '\n' && *eol != '\r') ++eol;
        if (*eol == '\r' && eol[1] == '\n') {
            *eol = '\0';
            cursor = eol + 2;
        } else if (*eol) {
            *eol = '\0';
            cursor = eol + 1;
        } else {
            cursor = eol;
        }

        const char *p = skip_ws(line);
        if (!*p) continue;

        char kw[32];
        if (!read_token(&p, kw, sizeof(kw))) {
            free(text); free(cue_dir_final_w); free(cue_dir_w);
            return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0,
                               "Overlong or malformed CUE directive at line %d", line_no);
        }

        if (ascii_eq_ci(kw, "REM") || ascii_eq_ci(kw, "CATALOG") ||
            ascii_eq_ci(kw, "CDTEXTFILE") || ascii_eq_ci(kw, "FLAGS") ||
            ascii_eq_ci(kw, "ISRC") || ascii_eq_ci(kw, "PERFORMER") ||
            ascii_eq_ci(kw, "SONGWRITER") || ascii_eq_ci(kw, "TITLE")) {
            continue;
        }

        if (ascii_eq_ci(kw, "FILE")) {
            char fname[512], ftype[64];
            if (!parse_cue_file_directive(p, fname, sizeof(fname), ftype, sizeof(ftype))) {
                free(text); free(cue_dir_final_w); free(cue_dir_w);
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0,
                                   "Malformed FILE directive at CUE line %d", line_no);
            }
            if (!validate_cue_rel_path_safe(fname, res->error_detail, sizeof(res->error_detail))) {
                free(text); free(cue_dir_final_w); free(cue_dir_w);
                res->status = TK_DISC_ERR_UNSAFE_PATH;
                res->failing_track = 0;
                return TK_DISC_ERR_UNSAFE_PATH;
            }
            if (!ascii_eq_ci(ftype, "BINARY")) {
                free(text); free(cue_dir_final_w); free(cue_dir_w);
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0,
                                   "Unsupported CUE FILE type '%s' at line %d (BINARY required)", ftype, line_no);
            }
            if (src->file_count >= TK_MAX_CUE_FILES) {
                free(text); free(cue_dir_final_w); free(cue_dir_w);
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0, "Too many FILE entries in CUE");
            }
            cur_file_idx = src->file_count++;
            snprintf(src->files[cur_file_idx].name, sizeof(src->files[cur_file_idx].name), "%s", fname);
            src->files[cur_file_idx].handle = INVALID_HANDLE_VALUE;
            src->files[cur_file_idx].first_track_num = 0;
            cur_track_idx = -1;
            continue;
        }

        if (ascii_eq_ci(kw, "TRACK")) {
            if (cur_file_idx < 0) {
                free(text); free(cue_dir_final_w); free(cue_dir_w);
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0,
                                   "TRACK directive before FILE at CUE line %d", line_no);
            }
            char num_tok[32], mode_tok[64];
            if (!read_token(&p, num_tok, sizeof(num_tok)) ||
                !read_token(&p, mode_tok, sizeof(mode_tok))) {
                free(text); free(cue_dir_final_w); free(cue_dir_w);
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0,
                                   "Malformed TRACK directive at CUE line %d", line_no);
            }
            char *endp = NULL;
            long tn = strtol(num_tok, &endp, 10);
            if (!endp || *endp != '\0' || tn < 1 || tn > TK_MAX_CUE_TRACKS) {
                free(text); free(cue_dir_final_w); free(cue_dir_w);
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0,
                                   "Invalid track number '%s' at CUE line %d", num_tok, line_no);
            }
            if (parsed_count >= TK_MAX_CUE_TRACKS || tn != parsed_count + 1) {
                free(text); free(cue_dir_final_w); free(cue_dir_w);
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, (int)tn,
                                   "Out-of-order track number %ld (expected %d) at CUE line %d",
                                   tn, parsed_count + 1, line_no);
            }
            cur_track_idx = parsed_count++;
            parsed[cur_track_idx].number = (int)tn;
            parsed[cur_track_idx].mode = parse_cue_track_mode(mode_tok);
            parsed[cur_track_idx].file_index = cur_file_idx;
            if (src->files[cur_file_idx].first_track_num == 0) {
                src->files[cur_file_idx].first_track_num = (int)tn;
            }
            continue;
        }

        if (ascii_eq_ci(kw, "PREGAP")) {
            char msf_tok[32];
            uint32_t frames = 0;
            if (cur_track_idx < 0 || !read_token(&p, msf_tok, sizeof(msf_tok)) ||
                !parse_msf(msf_tok, &frames)) {
                free(text); free(cue_dir_final_w); free(cue_dir_w);
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT,
                                   cur_track_idx >= 0 ? parsed[cur_track_idx].number : 0,
                                   "Malformed PREGAP at CUE line %d", line_no);
            }
            parsed[cur_track_idx].pregap = frames;
            continue;
        }

        if (ascii_eq_ci(kw, "POSTGAP")) {
            char msf_tok[32];
            uint32_t frames = 0;
            if (cur_track_idx < 0 || !read_token(&p, msf_tok, sizeof(msf_tok)) ||
                !parse_msf(msf_tok, &frames)) {
                free(text); free(cue_dir_final_w); free(cue_dir_w);
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT,
                                   cur_track_idx >= 0 ? parsed[cur_track_idx].number : 0,
                                   "Malformed POSTGAP at CUE line %d", line_no);
            }
            parsed[cur_track_idx].postgap = frames;
            continue;
        }

        if (ascii_eq_ci(kw, "INDEX")) {
            char idx_tok[32], msf_tok[32];
            uint32_t frames = 0;
            if (cur_track_idx < 0 ||
                !read_token(&p, idx_tok, sizeof(idx_tok)) ||
                !read_token(&p, msf_tok, sizeof(msf_tok)) ||
                !parse_msf(msf_tok, &frames)) {
                free(text); free(cue_dir_final_w); free(cue_dir_w);
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT,
                                   cur_track_idx >= 0 ? parsed[cur_track_idx].number : 0,
                                   "Malformed INDEX at CUE line %d", line_no);
            }
            char *endp = NULL;
            long idx_num = strtol(idx_tok, &endp, 10);
            if (!endp || *endp != '\0' || idx_num < 0 || idx_num > 99) {
                free(text); free(cue_dir_final_w); free(cue_dir_w);
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, parsed[cur_track_idx].number,
                                   "Invalid INDEX number '%s' at CUE line %d", idx_tok, line_no);
            }
            if (idx_num == 0) {
                parsed[cur_track_idx].has_index00 = true;
                parsed[cur_track_idx].index00 = frames;
            } else if (idx_num == 1) {
                parsed[cur_track_idx].has_index01 = true;
                parsed[cur_track_idx].index01 = frames;
            }
            continue;
        }

        free(text); free(cue_dir_final_w); free(cue_dir_w);
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0,
                           "Unknown CUE directive '%s' at line %d", kw, line_no);
    }

    free(text);

    if (src->file_count == 0 || parsed_count == 0) {
        free(cue_dir_final_w); free(cue_dir_w);
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0, "CUE sheet defines no FILE/TRACK entries");
    }

    for (int i = 0; i < parsed_count; ++i) {
        if (!parsed[i].has_index01) {
            free(cue_dir_final_w); free(cue_dir_w);
            return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, parsed[i].number,
                               "Track %d is missing INDEX 01", parsed[i].number);
        }
        if (parsed[i].has_index00 && parsed[i].index00 > parsed[i].index01) {
            free(cue_dir_final_w); free(cue_dir_w);
            return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, parsed[i].number,
                               "Track %d has INDEX 00 after INDEX 01", parsed[i].number);
        }
    }

    /* Pass 2: Safely resolve and open every referenced FILE within cue_dir */
    for (int fi = 0; fi < src->file_count; ++fi) {
        TkDiscStatus st = resolve_and_open_cue_file_safe(
            cue_dir_w, cue_dir_final_w, src->files[fi].name,
            &src->files[fi].handle, &src->files[fi].size,
            res->error_detail, sizeof(res->error_detail));
        if (st != TK_DISC_OK) {
            free(cue_dir_final_w); free(cue_dir_w);
            res->status = st;
            res->failing_track = src->files[fi].first_track_num;
            return st;
        }
    }
    free(cue_dir_final_w);
    free(cue_dir_w);

    /* Validate BIN sizes & build unified track layout matching ImageReader */
    for (int fi = 0; fi < src->file_count; ++fi) {
        /* If any track in this file has a non-2352 mode, check mode mismatch before % 2352! */
        bool has_non2352_mode = false;
        for (int ti = 0; ti < parsed_count; ++ti) {
            if (parsed[ti].file_index == fi &&
                parsed[ti].mode != TK_MODE_MODE2_2352 &&
                parsed[ti].mode != TK_MODE_AUDIO &&
                parsed[ti].mode != TK_MODE_MODE1_2352) {
                has_non2352_mode = true;
            }
        }
        if (src->files[fi].size == 0) {
            return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, src->files[fi].first_track_num,
                               "Track file '%s' is empty (0 bytes)", src->files[fi].name);
        }
        if (!has_non2352_mode && (src->files[fi].size % TK_RAW_SECTOR_SIZE) != 0) {
            return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, src->files[fi].first_track_num,
                               "Track file '%s' size (%llu bytes) is not a multiple of 2352 bytes (truncated BIN)",
                               src->files[fi].name, (unsigned long long)src->files[fi].size);
        }
    }

    /* Check track modes for any non-2352 tracks early (e.g. MODE1/2048 cooked ISO in CUE) */
    for (int ti = 0; ti < parsed_count; ++ti) {
        if (parsed[ti].mode != TK_MODE_MODE2_2352 &&
            parsed[ti].mode != TK_MODE_AUDIO &&
            parsed[ti].mode != TK_MODE_MODE1_2352) {
            return fail_result(res, TK_DISC_ERR_TRACK_MODE_MISMATCH, parsed[ti].number,
                               "Track %d has unsupported non-2352 mode %s",
                               parsed[ti].number, track_mode_name(parsed[ti].mode));
        }
    }

    /* Lay out disc spans & tracks identically to PSXRecomp ImageReader */
    uint32_t disc_lba = 0;
    src->track_count = 0;
    for (int fi = 0; fi < src->file_count; ++fi) {
        uint64_t fsecs64 = src->files[fi].size / TK_RAW_SECTOR_SIZE;
        if (fsecs64 == 0 || fsecs64 > UINT32_MAX) {
            return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, src->files[fi].first_track_num,
                               "Track file '%s' has invalid sector count", src->files[fi].name);
        }
        uint32_t n = (uint32_t)fsecs64;
        uint32_t file_cursor = 0;

        for (int pi = 0; pi < parsed_count; ++pi) {
            const TkParsedCueTrack *p = &parsed[pi];
            if (p->file_index != fi) continue;

            uint32_t region = p->has_index00 ? p->index00 : p->index01;
            if (p->index01 >= n || region >= n) {
                return fail_result(res, TK_DISC_ERR_TRACK_LENGTH_MISMATCH, p->number,
                                   "BIN file '%s' (%u sectors) is truncated before track %d INDEX 01 (%u)",
                                   src->files[fi].name, n, p->number, p->index01);
            }
            if (region < file_cursor) {
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, p->number,
                                   "Track %d INDEX (%u) overlaps previous track (%u)",
                                   p->number, region, file_cursor);
            }
            /* Account for any leading sectors in the file before the first track's region */
            if (region > file_cursor) {
                if ((uint64_t)disc_lba + (uint64_t)(region - file_cursor) > UINT32_MAX) {
                    return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, p->number, "Disc LBA overflow");
                }
                disc_lba += (region - file_cursor);
                file_cursor = region;
            }

            /* Find end of this track's stored region inside file fi */
            uint32_t end = n;
            for (int qi = pi + 1; qi < parsed_count; ++qi) {
                if (parsed[qi].file_index != fi) continue;
                uint32_t next_reg = parsed[qi].has_index00 ? parsed[qi].index00 : parsed[qi].index01;
                if (next_reg > n) next_reg = n;
                end = next_reg;
                break;
            }
            if (end <= region || p->index01 >= end) {
                return fail_result(res, TK_DISC_ERR_TRACK_LENGTH_MISMATCH, p->number,
                                   "Track %d has zero or negative stored length in '%s'",
                                   p->number, src->files[fi].name);
            }

            uint32_t stored_frames = end - region;
            uint32_t stored_pregap = p->index01 - region;
            uint64_t tr_total64 = (uint64_t)p->pregap + (uint64_t)stored_frames + (uint64_t)p->postgap;
            if ((uint64_t)disc_lba + tr_total64 > UINT32_MAX) {
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, p->number, "Disc LBA overflow");
            }

            TkDiscTrack *tr = &src->tracks[src->track_count++];
            memset(tr, 0, sizeof(*tr));
            tr->number = p->number;
            tr->mode = p->mode;
            tr->stored_frames = stored_frames;
            tr->virtual_pregap = p->pregap;
            tr->stored_pregap = stored_pregap;
            tr->postgap = p->postgap;
            tr->total_frames = (uint32_t)tr_total64;
            tr->pregap_lba = disc_lba;
            tr->start_lba = disc_lba + p->pregap + stored_pregap;
            tr->file_index = fi;
            tr->file_sector_start = region;

            disc_lba += tr->total_frames;
            file_cursor = end;
        }
        /* Trailing unowned sectors in a file without tracks */
        if (file_cursor < n) {
            if ((uint64_t)disc_lba + (uint64_t)(n - file_cursor) > UINT32_MAX) {
                return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0, "Disc LBA overflow");
            }
            disc_lba += (n - file_cursor);
        }
    }

    src->leadout_lba = disc_lba;
    return TK_DISC_OK;
}

static TkDiscStatus open_disc_source(const char *input_path_utf8,
                                     const char *libchdr_dll_utf8,
                                     TkDiscSource *src,
                                     TkDiscVerifyResult *res) {
    if (!input_path_utf8 || input_path_utf8[0] == '\0') {
        return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0, "Input path is empty");
    }
    if (!validate_host_path_safe(input_path_utf8, res->error_detail, sizeof(res->error_detail))) {
        res->status = TK_DISC_ERR_UNSAFE_PATH;
        res->failing_track = 0;
        return TK_DISC_ERR_UNSAFE_PATH;
    }

    if (ascii_ends_with_ci(input_path_utf8, ".chd")) {
        return open_chd_source(input_path_utf8, libchdr_dll_utf8, src, res);
    }
    if (ascii_ends_with_ci(input_path_utf8, ".cue")) {
        return open_cue_source(input_path_utf8, src, res);
    }

    return fail_result(res, TK_DISC_ERR_INVALID_FORMAT, 0,
                       "Unsupported disc format; select a .chd or .cue image (bare .bin/.iso cannot carry the 14-track TOC)");
}

/* =========================================================================
 * ISO9660 Reader (Arbitrary Nested Directories, 2352-byte MODE2/2352)
 * ========================================================================= */

typedef bool (*TkReadUserSectorFn)(void *ctx, uint32_t lba, uint8_t out_2048[TK_USER_SECTOR_SIZE],
                                   char *err_buf, size_t err_cap);

typedef struct TkIsoReader {
    TkReadUserSectorFn read_sector;
    void              *ctx;
    uint32_t           max_sectors;
    uint32_t           root_lba;
    uint32_t           root_size;
    char               volume_id[33];
    uint8_t            pvd_creation[17];
} TkIsoReader;

typedef struct TkIsoEntry {
    uint32_t lba;
    uint32_t size;
    bool     is_dir;
} TkIsoEntry;

typedef struct TkTrack1SectorCtx {
    TkDiscSource *src;
} TkTrack1SectorCtx;

static bool read_user_sector_from_source(void *ctx, uint32_t lba,
                                         uint8_t out_2048[TK_USER_SECTOR_SIZE],
                                         char *err_buf, size_t err_cap) {
    TkTrack1SectorCtx *sctx = (TkTrack1SectorCtx *)ctx;
    if (!sctx || !sctx->src || sctx->src->track_count < 1) return false;
    const TkDiscTrack *t1 = &sctx->src->tracks[0];
    uint64_t track_sec = (uint64_t)t1->virtual_pregap + (uint64_t)t1->stored_pregap + (uint64_t)lba;
    if (track_sec >= (uint64_t)t1->total_frames) {
        set_error_buf(err_buf, err_cap, "ISO9660 sector LBA %u out of Track 1 bounds (%u)", lba, t1->total_frames);
        return false;
    }
    uint8_t raw[TK_RAW_SECTOR_SIZE];
    if (disc_source_read_track_sector(sctx->src, t1, (uint32_t)track_sec, raw, err_buf, err_cap) != TK_DISC_OK) {
        return false;
    }
    if (memcmp(raw, kCdSync, sizeof(kCdSync)) != 0 || raw[15] != 2u) {
        set_error_buf(err_buf, err_cap, "Sector LBA %u is not a valid MODE2/2352 data sector", lba);
        return false;
    }
    memcpy(out_2048, raw + TK_MODE2_USER_OFFSET, TK_USER_SECTOR_SIZE);
    return true;
}

typedef struct TkBinHandleSectorCtx {
    HANDLE   handle;
    uint32_t max_sectors;
} TkBinHandleSectorCtx;

static bool read_user_sector_from_bin_handle(void *ctx, uint32_t lba,
                                             uint8_t out_2048[TK_USER_SECTOR_SIZE],
                                             char *err_buf, size_t err_cap) {
    TkBinHandleSectorCtx *bctx = (TkBinHandleSectorCtx *)ctx;
    if (!bctx || lba >= bctx->max_sectors) {
        set_error_buf(err_buf, err_cap, "ISO9660 sector LBA %u out of BIN bounds (%u)",
                      lba, bctx ? bctx->max_sectors : 0u);
        return false;
    }
    uint8_t raw[TK_RAW_SECTOR_SIZE];
    if (!read_all_handle(bctx->handle, (uint64_t)lba * TK_RAW_SECTOR_SIZE, raw, TK_RAW_SECTOR_SIZE)) {
        set_error_buf(err_buf, err_cap, "Failed reading sector LBA %u from BIN", lba);
        return false;
    }
    if (memcmp(raw, kCdSync, sizeof(kCdSync)) != 0 || raw[15] != 2u) {
        set_error_buf(err_buf, err_cap, "Sector LBA %u is not a valid MODE2/2352 data sector", lba);
        return false;
    }
    memcpy(out_2048, raw + TK_MODE2_USER_OFFSET, TK_USER_SECTOR_SIZE);
    return true;
}

static bool iso_init(TkIsoReader *iso, TkReadUserSectorFn fn, void *ctx,
                     uint32_t max_sectors, char *err_buf, size_t err_cap) {
    memset(iso, 0, sizeof(*iso));
    iso->read_sector = fn;
    iso->ctx = ctx;
    iso->max_sectors = max_sectors;
    if (max_sectors <= 16u) {
        set_error_buf(err_buf, err_cap, "Data track too short for ISO9660 PVD");
        return false;
    }
    uint8_t pvd[TK_USER_SECTOR_SIZE];
    if (!fn(ctx, 16u, pvd, err_buf, err_cap)) {
        return false;
    }
    if (pvd[0] != 0x01u || memcmp(pvd + 1, "CD001", 5) != 0 || pvd[6] != 0x01u) {
        set_error_buf(err_buf, err_cap, "No ISO9660 CD001 Primary Volume Descriptor at LBA 16");
        return false;
    }
    size_t vlen = 32;
    while (vlen > 0 && (pvd[40 + vlen - 1] == ' ' || pvd[40 + vlen - 1] == '\0')) {
        --vlen;
    }
    memcpy(iso->volume_id, pvd + 40, vlen);
    iso->volume_id[vlen] = '\0';
    memcpy(iso->pvd_creation, pvd + 813, 17);

    iso->root_lba  = load_le32(pvd + 156 + 2);
    iso->root_size = load_le32(pvd + 156 + 10);
    if (iso->root_lba == 0 || iso->root_size == 0 || iso->root_size > 16u * 1024u * 1024u) {
        set_error_buf(err_buf, err_cap, "Invalid ISO9660 root directory record");
        return false;
    }
    return true;
}

static bool iso_find_in_dir(const TkIsoReader *iso, uint32_t dir_lba, uint32_t dir_size,
                            const char *want, size_t want_len,
                            TkIsoEntry *out_entry, char *err_buf, size_t err_cap) {
    if (dir_lba == 0 || dir_size == 0 || dir_size > 16u * 1024u * 1024u) {
        set_error_buf(err_buf, err_cap, "Invalid ISO9660 directory extent");
        return false;
    }
    uint64_t nsecs64 = ((uint64_t)dir_size + TK_USER_SECTOR_SIZE - 1u) / TK_USER_SECTOR_SIZE;
    if (nsecs64 == 0 || dir_lba >= iso->max_sectors || nsecs64 > (uint64_t)(iso->max_sectors - dir_lba)) {
        set_error_buf(err_buf, err_cap, "ISO9660 directory LBA %u exceeds track bounds", dir_lba);
        return false;
    }

    /* Strip optional ;version from want */
    for (size_t i = 0; i < want_len; ++i) {
        if (want[i] == ';') {
            want_len = i;
            break;
        }
    }

    uint8_t sec[TK_USER_SECTOR_SIZE];
    uint32_t bytes_left = dir_size;
    for (uint32_t si = 0; si < (uint32_t)nsecs64; ++si) {
        if (!iso->read_sector(iso->ctx, dir_lba + si, sec, err_buf, err_cap)) {
            return false;
        }
        uint32_t limit = bytes_left < TK_USER_SECTOR_SIZE ? bytes_left : TK_USER_SECTOR_SIZE;
        uint32_t off = 0;
        while (off < limit) {
            uint8_t reclen = sec[off];
            if (reclen == 0) break;
            if (reclen < 33u || off + reclen > limit) break;
            uint8_t nlen = sec[off + 32];
            if (33u + (uint32_t)nlen > reclen) break;

            const char *ename = (const char *)(sec + off + 33);
            if (!(nlen == 1 && (ename[0] == '\x00' || ename[0] == '\x01'))) {
                size_t clean_len = nlen;
                for (size_t k = 0; k < clean_len; ++k) {
                    if (ename[k] == ';') {
                        clean_len = k;
                        break;
                    }
                }
                if (ascii_eq_ci_n(ename, clean_len, want, want_len)) {
                    out_entry->lba = load_le32(sec + off + 2);
                    out_entry->size = load_le32(sec + off + 10);
                    out_entry->is_dir = (sec[off + 25] & 0x02u) != 0;
                    return true;
                }
            }
            off += reclen;
        }
        bytes_left -= limit;
    }
    return false;
}

static bool iso_find_path(const TkIsoReader *iso, const char *path,
                          TkIsoEntry *out_entry, char *err_buf, size_t err_cap) {
    if (!path || !path[0]) {
        set_error_buf(err_buf, err_cap, "Empty ISO9660 path");
        return false;
    }
    const char *p = path;
    while (*p == '/' || *p == '\\') ++p;
    if (!*p) {
        set_error_buf(err_buf, err_cap, "ISO9660 path names root directory, not a file");
        return false;
    }

    uint32_t cur_lba = iso->root_lba;
    uint32_t cur_size = iso->root_size;
    TkIsoEntry entry;
    memset(&entry, 0, sizeof(entry));

    while (*p) {
        const char *start = p;
        while (*p && *p != '/' && *p != '\\') ++p;
        size_t clen = (size_t)(p - start);
        while (*p == '/' || *p == '\\') ++p;
        bool is_last = (*p == '\0');

        if (clen == 0 || (clen == 2 && start[0] == '.' && start[1] == '.')) {
            set_error_buf(err_buf, err_cap, "Invalid ISO9660 path: %s", path);
            return false;
        }
        if (clen == 1 && start[0] == '.') {
            if (is_last) return false;
            continue;
        }

        if (!iso_find_in_dir(iso, cur_lba, cur_size, start, clen, &entry, err_buf, err_cap)) {
            if (err_buf && err_buf[0] == '\0') {
                set_error_buf(err_buf, err_cap, "ISO9660 file not found: %s", path);
            }
            return false;
        }

        if (!is_last) {
            if (!entry.is_dir) {
                set_error_buf(err_buf, err_cap, "ISO9660 path component is not a directory: %s", path);
                return false;
            }
            cur_lba = entry.lba;
            cur_size = entry.size;
        } else {
            *out_entry = entry;
            return true;
        }
    }
    return false;
}

static bool iso_read_file_alloc(const TkIsoReader *iso, const TkIsoEntry *entry,
                                uint8_t **out_buf, size_t *out_size,
                                char *err_buf, size_t err_cap) {
    *out_buf = NULL;
    *out_size = 0;
    if (entry->is_dir) {
        set_error_buf(err_buf, err_cap, "ISO9660 target is a directory");
        return false;
    }
    if (entry->size > 64u * 1024u * 1024u) {
        set_error_buf(err_buf, err_cap, "ISO9660 file size %u exceeds 64 MiB safety limit", entry->size);
        return false;
    }
    uint64_t nsecs64 = ((uint64_t)entry->size + TK_USER_SECTOR_SIZE - 1u) / TK_USER_SECTOR_SIZE;
    if (nsecs64 > 0 && (entry->lba >= iso->max_sectors || nsecs64 > (uint64_t)(iso->max_sectors - entry->lba))) {
        set_error_buf(err_buf, err_cap, "ISO9660 file extent (LBA %u, %u bytes) exceeds image bounds",
                      entry->lba, entry->size);
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc(entry->size > 0 ? (size_t)entry->size : 1u);
    if (!buf) {
        set_error_buf(err_buf, err_cap, "Out of memory allocating %u bytes", entry->size);
        return false;
    }

    uint8_t sec[TK_USER_SECTOR_SIZE];
    uint32_t done = 0;
    uint32_t lba = entry->lba;
    while (done < entry->size) {
        uint32_t take = entry->size - done;
        if (take > TK_USER_SECTOR_SIZE) take = TK_USER_SECTOR_SIZE;
        if (take == TK_USER_SECTOR_SIZE) {
            if (!iso->read_sector(iso->ctx, lba, buf + done, err_buf, err_cap)) {
                free(buf);
                return false;
            }
        } else {
            if (!iso->read_sector(iso->ctx, lba, sec, err_buf, err_cap)) {
                free(buf);
                return false;
            }
            memcpy(buf + done, sec, take);
        }
        done += take;
        ++lba;
    }

    *out_buf = buf;
    *out_size = (size_t)entry->size;
    return true;
}

/* =========================================================================
 * SYSTEM.CNF Serial Parser & PS-X EXE Header Validation
 * ========================================================================= */

static bool normalize_psx_serial(const char *raw, char out_serial[16]) {
    char alnum[32];
    size_t n = 0;
    for (const char *p = raw; *p && n < 31; ++p) {
        if (isalnum((unsigned char)*p)) {
            alnum[n++] = ascii_toupper_c(*p);
        }
    }
    alnum[n] = '\0';
    if (n == 10 && isalpha((unsigned char)alnum[4])) {
        if (strncmp(alnum, "SCUS", 4) == 0 || strncmp(alnum, "SLUS", 4) == 0 ||
            strncmp(alnum, "SCES", 4) == 0 || strncmp(alnum, "SLES", 4) == 0 ||
            strncmp(alnum, "SCPS", 4) == 0 || strncmp(alnum, "SLPS", 4) == 0 ||
            strncmp(alnum, "SLPM", 4) == 0 || strncmp(alnum, "SCPM", 4) == 0) {
            memmove(alnum + 4, alnum + 5, 6);
            --n;
        }
    }
    if (n < 9) return false;
    for (int i = 0; i < 4; ++i) {
        if (!isalpha((unsigned char)alnum[i])) return false;
    }
    for (int i = 4; i < 9; ++i) {
        if (!isdigit((unsigned char)alnum[i])) return false;
    }
    memcpy(out_serial, alnum, 4);
    out_serial[4] = '-';
    memcpy(out_serial + 5, alnum + 4, 5);
    out_serial[10] = '\0';
    return true;
}

static bool parse_system_cnf_boot(const uint8_t *buf, size_t len,
                                  char out_boot_exe[64], char out_serial[16]) {
    out_boot_exe[0] = '\0';
    out_serial[0] = '\0';
    const char *key = "cdrom:";
    const size_t klen = 6;
    for (size_t i = 0; i + klen < len; ++i) {
        bool hit = true;
        for (size_t k = 0; k < klen; ++k) {
            if (ascii_tolower_c((char)buf[i + k]) != key[k]) {
                hit = false;
                break;
            }
        }
        if (!hit) continue;
        size_t j = i + klen;
        while (j < len && (buf[j] == '\\' || buf[j] == '/')) ++j;
        char tok[64];
        size_t tlen = 0;
        while (j < len && tlen < sizeof(tok) - 1u) {
            char c = (char)buf[j];
            if (c == ';' || c == '\r' || c == '\n' || c == ' ' || c == '\t' || c == '\0') break;
            tok[tlen++] = c;
            ++j;
        }
        tok[tlen] = '\0';
        const char *slash = strrchr(tok, '\\');
        const char *fslash = strrchr(tok, '/');
        const char *base = tok;
        if (slash && slash + 1 > base) base = slash + 1;
        if (fslash && fslash + 1 > base) base = fslash + 1;
        if (base[0] != '\0') {
            snprintf(out_boot_exe, 64, "%s", base);
            normalize_psx_serial(base, out_serial);
            return true;
        }
    }
    return false;
}

typedef struct TkPsxExeHeader {
    uint32_t pc0;
    uint32_t gp0;
    uint32_t load_addr;
    uint32_t payload_size;
    uint32_t sp_base;
    uint32_t sp_offset;
} TkPsxExeHeader;

static bool parse_psx_exe_header(const uint8_t *buf, size_t size, TkPsxExeHeader *out) {
    if (size < 0x800u) return false;
    if (memcmp(buf, "PS-X EXE", 8) != 0) return false;
    out->pc0          = load_le32(buf + 0x10);
    out->gp0          = load_le32(buf + 0x14);
    out->load_addr    = load_le32(buf + 0x18);
    out->payload_size = load_le32(buf + 0x1C);
    out->sp_base      = load_le32(buf + 0x30);
    out->sp_offset    = load_le32(buf + 0x34);
    return true;
}

/* =========================================================================
 * PSXRecomp TOC Fingerprint (psxrecomp-toc-v1)
 * ========================================================================= */

static void compute_psxrecomp_toc_fp(const TkDiscSource *src, char out_hex[65]) {
    TkSha256Ctx ctx;
    sha256_init(&ctx);

    char line[160];
    int n = snprintf(line, sizeof(line), "psxrecomp-toc-v1\ntracks=%d\nleadout=%u\n",
                     src->track_count, src->leadout_lba);
    if (n > 0) {
        size_t len = (size_t)n < sizeof(line) ? (size_t)n : (sizeof(line) - 1u);
        sha256_update(&ctx, (const uint8_t *)line, len);
    }

    for (int i = 0; i < src->track_count; ++i) {
        const TkDiscTrack *tr = &src->tracks[i];
        int is_audio = (tr->mode == TK_MODE_AUDIO) ? 1 : 0;
        n = snprintf(line, sizeof(line), "t=%d,a=%d,start=%u,pregap=%u\n",
                     tr->number, is_audio, tr->start_lba, tr->pregap_lba);
        if (n > 0) {
            size_t len = (size_t)n < sizeof(line) ? (size_t)n : (sizeof(line) - 1u);
            sha256_update(&ctx, (const uint8_t *)line, len);
        }
    }

    sha256_final_hex(&ctx, out_hex);
}

/* =========================================================================
 * Quick Revision Peek & Geometry Validation
 * ========================================================================= */

/* Peek at Track 1's ISO9660 SYSTEM.CNF and PS-X EXE headers (if a valid ISO9660
   filesystem exists) so an alternate revision with the same serial SLUS-00752
   (e.g. the old Aug 10 1998 13-track beta with entry 0x801B25E8) is immediately
   flagged as TK_DISC_ERR_WRONG_REVISION rather than a generic track-count error. */
static TkDiscStatus peek_wrong_revision(TkDiscSource *src, TkDiscVerifyResult *res) {
    if (src->track_count < 1 || src->tracks[0].mode != TK_MODE_MODE2_2352 ||
        src->tracks[0].total_frames <= 16u) {
        return TK_DISC_OK;
    }

    TkTrack1SectorCtx sctx;
    sctx.src = src;
    TkIsoReader iso;
    char tmp_err[256] = {0};
    if (!iso_init(&iso, read_user_sector_from_source, &sctx,
                  src->tracks[0].total_frames, tmp_err, sizeof(tmp_err))) {
        /* Not a readable ISO9660 Track 1 — defer to geometry / ISO checks */
        return TK_DISC_OK;
    }

    TkIsoEntry cnf_entry;
    tmp_err[0] = '\0';
    if (!iso_find_path(&iso, "SYSTEM.CNF", &cnf_entry, tmp_err, sizeof(tmp_err))) {
        return TK_DISC_OK;
    }
    if (cnf_entry.is_dir || cnf_entry.size == 0 || cnf_entry.size > 4096u) {
        return TK_DISC_OK;
    }

    uint8_t *cnf_buf = NULL;
    size_t cnf_sz = 0;
    if (!iso_read_file_alloc(&iso, &cnf_entry, &cnf_buf, &cnf_sz, tmp_err, sizeof(tmp_err))) {
        return TK_DISC_OK;
    }

    char boot_exe[64], serial[16];
    bool parsed_cnf = parse_system_cnf_boot(cnf_buf, cnf_sz, boot_exe, serial);
    free(cnf_buf);
    if (!parsed_cnf) {
        return TK_DISC_OK;
    }

    if (serial[0] != '\0' && !ascii_eq_ci(serial, TK_EXPECTED_SERIAL)) {
        return fail_result(res, TK_DISC_ERR_WRONG_REVISION, 1,
                           "Unsupported PlayStation disc serial '%s' (expected %s, build %s)",
                           serial, TK_EXPECTED_SERIAL, TK_TITLE_KEY);
    }
    if (!ascii_eq_ci(boot_exe, TK_EXPECTED_BOOT_EXE)) {
        return fail_result(res, TK_DISC_ERR_WRONG_REVISION, 1,
                           "Unsupported boot executable '%s' (expected %s)",
                           boot_exe, TK_EXPECTED_BOOT_EXE);
    }

    /* Check SLUS_007.52 PS-X EXE header (first 2048 bytes) */
    TkIsoEntry boot_entry;
    tmp_err[0] = '\0';
    if (iso_find_path(&iso, TK_EXPECTED_BOOT_EXE, &boot_entry, tmp_err, sizeof(tmp_err)) &&
        !boot_entry.is_dir && boot_entry.size >= 0x800u && boot_entry.lba < iso.max_sectors) {
        uint8_t hdr_sec[TK_USER_SECTOR_SIZE];
        if (iso.read_sector(iso.ctx, boot_entry.lba, hdr_sec, tmp_err, sizeof(tmp_err))) {
            TkPsxExeHeader h;
            if (parse_psx_exe_header(hdr_sec, sizeof(hdr_sec), &h)) {
                const TkExpectedIsoFile *exp_boot = &kExpectedIsoFiles[1];
                if (h.load_addr != exp_boot->load_addr ||
                    h.pc0 != exp_boot->entry_pc ||
                    h.payload_size != exp_boot->payload_size ||
                    h.gp0 != exp_boot->gp ||
                    h.sp_base != exp_boot->sp ||
                    h.sp_offset != exp_boot->sp_offset ||
                    boot_entry.size != exp_boot->size) {
                    if (h.pc0 == 0x801B25E8u && src->track_count == 13) {
                        return fail_result(res, TK_DISC_ERR_WRONG_REVISION, 1,
                                           "Wrong Thrill Kill revision with serial %s: detected 1998-08-10 13-track beta "
                                           "(SLUS_007.52 entry=0x%08X); expected %s 14-track Full Uncensored (entry=0x%08X)",
                                           TK_EXPECTED_SERIAL, h.pc0, TK_TITLE_KEY, exp_boot->entry_pc);
                    }
                    return fail_result(res, TK_DISC_ERR_WRONG_REVISION, 1,
                                       "Wrong Thrill Kill revision with serial %s: SLUS_007.52 header "
                                       "(load=0x%08X entry=0x%08X payload=0x%X size=%u) does not match %s "
                                       "(expected load=0x%08X entry=0x%08X payload=0x%X size=%u)",
                                       TK_EXPECTED_SERIAL, h.load_addr, h.pc0, h.payload_size, boot_entry.size,
                                       TK_TITLE_KEY, exp_boot->load_addr, exp_boot->entry_pc,
                                       exp_boot->payload_size, exp_boot->size);
                }
            }
        }
    }

    /* Check GAME.EXE PS-X EXE header if present */
    TkIsoEntry game_entry;
    tmp_err[0] = '\0';
    if (iso_find_path(&iso, "GAME.EXE", &game_entry, tmp_err, sizeof(tmp_err)) &&
        !game_entry.is_dir && game_entry.size >= 0x800u && game_entry.lba < iso.max_sectors) {
        uint8_t hdr_sec[TK_USER_SECTOR_SIZE];
        if (iso.read_sector(iso.ctx, game_entry.lba, hdr_sec, tmp_err, sizeof(tmp_err))) {
            TkPsxExeHeader h;
            if (parse_psx_exe_header(hdr_sec, sizeof(hdr_sec), &h)) {
                const TkExpectedIsoFile *exp_game = &kExpectedIsoFiles[2];
                if (h.load_addr != exp_game->load_addr ||
                    h.pc0 != exp_game->entry_pc ||
                    h.payload_size != exp_game->payload_size ||
                    h.gp0 != exp_game->gp ||
                    h.sp_base != exp_game->sp ||
                    h.sp_offset != exp_game->sp_offset ||
                    game_entry.size != exp_game->size) {
                    return fail_result(res, TK_DISC_ERR_WRONG_REVISION, 1,
                                       "Wrong Thrill Kill revision with serial %s: GAME.EXE header "
                                       "(load=0x%08X entry=0x%08X payload=0x%X size=%u) does not match %s",
                                       TK_EXPECTED_SERIAL, h.load_addr, h.pc0, h.payload_size,
                                       game_entry.size, TK_TITLE_KEY);
                }
            }
        }
    }

    /* Check PSXDATA/PRACTICE.BIN presence if PSXDATA dir exists (distinguishes this beta from later build) */
    TkIsoEntry psxdata_entry, practice_entry;
    tmp_err[0] = '\0';
    if (iso_find_path(&iso, "PSXDATA", &psxdata_entry, tmp_err, sizeof(tmp_err)) && psxdata_entry.is_dir) {
        tmp_err[0] = '\0';
        if (!iso_find_path(&iso, "PSXDATA/PRACTICE.BIN", &practice_entry, tmp_err, sizeof(tmp_err))) {
            return fail_result(res, TK_DISC_ERR_WRONG_REVISION, 1,
                               "Wrong Thrill Kill revision with serial %s: PSXDATA/PRACTICE.BIN is absent",
                               TK_EXPECTED_SERIAL);
        }
    }

    return TK_DISC_OK;
}

static TkDiscStatus validate_toc_and_geometry(TkDiscSource *src, TkDiscVerifyResult *res) {
    /* 1. Revision peek (catches wrong revision with same serial SLUS-00752 before track count!) */
    TkDiscStatus rev_st = peek_wrong_revision(src, res);
    if (rev_st != TK_DISC_OK) return rev_st;

    /* 2. Track count check */
    if (src->track_count != TK_EXPECTED_TRACKS) {
        int missing_hint = (src->track_count < TK_EXPECTED_TRACKS) ? (src->track_count + 1) : 0;
        return fail_result(res, TK_DISC_ERR_TRACK_COUNT_MISMATCH, missing_hint,
                           "Expected %d tracks, found %d", TK_EXPECTED_TRACKS, src->track_count);
    }

    /* 3. Track mode check */
    for (int i = 0; i < TK_EXPECTED_TRACKS; ++i) {
        if (src->tracks[i].mode != kExpectedTracks[i].mode) {
            return fail_result(res, TK_DISC_ERR_TRACK_MODE_MISMATCH, i + 1,
                               "Track %d mode mismatch: expected %s, found %s",
                               i + 1, track_mode_name(kExpectedTracks[i].mode),
                               track_mode_name(src->tracks[i].mode));
        }
    }

    /* 4. Pregap & postgap check across all tracks BEFORE per-track lengths
          (so altering Track 2 PREGAP / INDEX 00 reports PREGAP_MISMATCH on Track 2, not Track 1 length!) */
    for (int i = 0; i < TK_EXPECTED_TRACKS; ++i) {
        const TkDiscTrack *tr = &src->tracks[i];
        const TkExpectedTrack *ex = &kExpectedTracks[i];
        uint32_t actual_pregap = tr->start_lba - tr->pregap_lba;
        if (actual_pregap != ex->pregap_frames || tr->postgap != 0u ||
            (tr->virtual_pregap > 0u && tr->stored_pregap > 0u)) {
            return fail_result(res, TK_DISC_ERR_PREGAP_MISMATCH, i + 1,
                               "Track %d pregap/postgap mismatch: expected pregap %u frames (postgap 0), "
                               "found pregap %u frames (virtual=%u stored=%u postgap=%u)",
                               i + 1, ex->pregap_frames, actual_pregap,
                               tr->virtual_pregap, tr->stored_pregap, tr->postgap);
        }
    }

    /* 5. Per-track frame length & LBA alignment check */
    for (int i = 0; i < TK_EXPECTED_TRACKS; ++i) {
        const TkDiscTrack *tr = &src->tracks[i];
        const TkExpectedTrack *ex = &kExpectedTracks[i];
        uint32_t actual_pregap = tr->start_lba - tr->pregap_lba;
        uint32_t payload_frames = tr->total_frames - actual_pregap;
        if (tr->total_frames != ex->total_frames || payload_frames != ex->stored_frames) {
            return fail_result(res, TK_DISC_ERR_TRACK_LENGTH_MISMATCH, i + 1,
                               "Track %d length mismatch: expected %u logical (%u stored) frames, "
                               "found %u logical (%u stored) frames",
                               i + 1, ex->total_frames, ex->stored_frames,
                               tr->total_frames, payload_frames);
        }
        if (tr->pregap_lba != ex->pregap_lba || tr->start_lba != ex->start_lba) {
            return fail_result(res, TK_DISC_ERR_PREGAP_MISMATCH, i + 1,
                               "Track %d LBA alignment mismatch: expected pregap=%u start=%u, "
                               "found pregap=%u start=%u",
                               i + 1, ex->pregap_lba, ex->start_lba, tr->pregap_lba, tr->start_lba);
        }
    }

    if (src->leadout_lba != TK_EXPECTED_LEADOUT_LBA) {
        return fail_result(res, TK_DISC_ERR_TRACK_LENGTH_MISMATCH, 0,
                           "Total disc lead-out LBA mismatch: expected %u, found %u",
                           TK_EXPECTED_LEADOUT_LBA, src->leadout_lba);
    }

    /* 6. PSXRecomp TOC fingerprint (psxrecomp-toc-v1) */
    compute_psxrecomp_toc_fp(src, res->toc_fp);
    if (strcmp(res->toc_fp, TK_EXPECTED_TOC_FP) != 0) {
        return fail_result(res, TK_DISC_ERR_TOC_FP_MISMATCH, 0,
                           "PSXRecomp TOC fingerprint mismatch: got %s, expected %s",
                           res->toc_fp, TK_EXPECTED_TOC_FP);
    }

    return TK_DISC_OK;
}

/* =========================================================================
 * ISO9660 Target File & PS-X EXE Verification
 * ========================================================================= */

static TkDiscStatus verify_iso_targets(TkIsoReader *iso, TkDiscVerifyResult *res) {
    /* Volume ID must be blank for tk-us-19981013-uncensored */
    if (iso->volume_id[0] != '\0') {
        return fail_result(res, TK_DISC_ERR_WRONG_REVISION, 1,
                           "Unexpected ISO9660 volume ID '%s' (expected blank volume ID for %s)",
                           iso->volume_id, TK_TITLE_KEY);
    }

    for (size_t i = 0; i < TK_EXPECTED_ISO_FILE_COUNT; ++i) {
        const TkExpectedIsoFile *ex = &kExpectedIsoFiles[i];
        TkIsoEntry entry;
        char err[256] = {0};
        if (!iso_find_path(iso, ex->path, &entry, err, sizeof(err))) {
            return fail_result(res, TK_DISC_ERR_ISO_ERROR, 1,
                               "Required ISO9660 file missing: %s (%s)", ex->path, err);
        }
        if (entry.is_dir || entry.lba != ex->lba || entry.size != ex->size) {
            return fail_result(res, TK_DISC_ERR_EXE_HASH_MISMATCH, 1,
                               "ISO9660 metadata mismatch for %s: got LBA=%u size=%u, expected LBA=%u size=%u",
                               ex->path, entry.lba, entry.size, ex->lba, ex->size);
        }

        uint8_t *data = NULL;
        size_t sz = 0;
        if (!iso_read_file_alloc(iso, &entry, &data, &sz, err, sizeof(err))) {
            return fail_result(res, TK_DISC_ERR_ISO_ERROR, 1,
                               "Failed reading ISO9660 file %s: %s", ex->path, err);
        }

        if (ex->is_psx_exe) {
            TkPsxExeHeader h;
            if (!parse_psx_exe_header(data, sz, &h) ||
                h.load_addr != ex->load_addr ||
                h.pc0 != ex->entry_pc ||
                h.payload_size != ex->payload_size ||
                h.gp0 != ex->gp ||
                h.sp_base != ex->sp ||
                h.sp_offset != ex->sp_offset ||
                (uint64_t)0x800u + (uint64_t)h.payload_size > (uint64_t)sz) {
                free(data);
                return fail_result(res, TK_DISC_ERR_EXE_HASH_MISMATCH, 1,
                                   "PS-X EXE header validation failed for %s", ex->path);
            }
        }

        char got_sha256[65], got_sha1[41];
        sha256_buffer_hex(data, sz, got_sha256);
        sha1_buffer_hex(data, sz, got_sha1);
        free(data);

        if (strcmp(got_sha256, ex->sha256) != 0 || strcmp(got_sha1, ex->sha1) != 0) {
            return fail_result(res, TK_DISC_ERR_EXE_HASH_MISMATCH, 1,
                               "Digest mismatch for ISO9660 file %s (sha256=%s)",
                               ex->path, got_sha256);
        }
    }

    return TK_DISC_OK;
}

/* =========================================================================
 * Canonical CUE Generation
 * ========================================================================= */

static void format_msf(uint32_t frames, char out[16]) {
    uint32_t mm = frames / (75u * 60u);
    uint32_t rem = frames % (75u * 60u);
    uint32_t ss = rem / 75u;
    uint32_t ff = rem % 75u;
    snprintf(out, 16, "%02u:%02u:%02u", mm, ss, ff);
}

static bool append_fmt(char *buf, size_t cap, size_t *pos, const char *fmt, ...) TK_PRINTF_ATTR(4, 5);
static bool append_fmt(char *buf, size_t cap, size_t *pos, const char *fmt, ...) {
    if (!buf || !pos || *pos >= cap) return false;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *pos, cap - *pos, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - *pos) return false;
    *pos += (size_t)n;
    return true;
}

static size_t build_canonical_cue_text(char *buf, size_t cap) {
    size_t pos = 0;
    if (!append_fmt(buf, cap, &pos, "FILE \"game.bin\" BINARY\n")) return 0;
    for (int i = 0; i < TK_EXPECTED_TRACKS; ++i) {
        const TkExpectedTrack *ex = &kExpectedTracks[i];
        char msf_pg[16], msf1[16];
        if (!append_fmt(buf, cap, &pos, "  TRACK %02d %s\n",
                        ex->number, track_mode_name(ex->mode))) return 0;
        if (ex->pregap_frames > 0) {
            format_msf(ex->pregap_frames, msf_pg);
            if (!append_fmt(buf, cap, &pos, "    PREGAP %s\n", msf_pg)) return 0;
        }
        format_msf(ex->file_start_frame, msf1);
        if (!append_fmt(buf, cap, &pos, "    INDEX 01 %s\n", msf1)) return 0;
    }
    return pos;
}

static volatile LONG g_tmp_seq = 0;

/* =========================================================================
 * Public API Implementation
 * ========================================================================= */

const char *tk_disc_status_string(TkDiscStatus status) {
    switch (status) {
        case TK_DISC_OK:                        return "OK";
        case TK_DISC_ERR_IO:                    return "I/O error";
        case TK_DISC_ERR_UNSAFE_PATH:           return "Unsafe or disallowed file path";
        case TK_DISC_ERR_INVALID_FORMAT:        return "Invalid or unsupported disc image format";
        case TK_DISC_ERR_MISSING_PARENT_CHD:    return "CHD requires a missing parent image";
        case TK_DISC_ERR_MISSING_TRACK_FILE:    return "Missing track file referenced by CUE";
        case TK_DISC_ERR_TRACK_COUNT_MISMATCH:  return "Track count mismatch";
        case TK_DISC_ERR_TRACK_MODE_MISMATCH:   return "Track mode mismatch";
        case TK_DISC_ERR_TRACK_LENGTH_MISMATCH: return "Track length mismatch";
        case TK_DISC_ERR_PREGAP_MISMATCH:       return "Track pregap mismatch";
        case TK_DISC_ERR_TRACK_HASH_MISMATCH:   return "Track checksum mismatch";
        case TK_DISC_ERR_DISC_HASH_MISMATCH:    return "Full disc checksum mismatch";
        case TK_DISC_ERR_TOC_FP_MISMATCH:       return "TOC fingerprint mismatch";
        case TK_DISC_ERR_ISO_ERROR:             return "ISO9660 filesystem error";
        case TK_DISC_ERR_EXE_HASH_MISMATCH:     return "Executable or overlay checksum mismatch";
        case TK_DISC_ERR_WRONG_REVISION:        return "Unsupported game or disc revision";
        case TK_DISC_ERR_CANCELLED:             return "Verification cancelled";
        case TK_DISC_ERR_LIBCHDR_MISSING:       return "libchdr.dll missing or invalid";
        default:                                return "Unknown disc verification error";
    }
}

TkDiscStatus tk_disc_inspect_readonly(const char *input_path_utf8,
                                      const char *libchdr_dll_utf8,
                                      TkDiscVerifyResult *out_result) {
    TkDiscVerifyResult local;
    init_result(&local);

    TkDiscSource src;
    disc_source_init(&src);

    TkDiscStatus st = open_disc_source(input_path_utf8, libchdr_dll_utf8, &src, &local);
    if (st == TK_DISC_OK) {
        st = validate_toc_and_geometry(&src, &local);
    }

    if (st == TK_DISC_OK) {
        /* Confirm ISO9660 PVD, SYSTEM.CNF, SLUS_007.52, GAME.EXE are present & readable */
        TkTrack1SectorCtx sctx;
        sctx.src = &src;
        TkIsoReader iso;
        char err[256] = {0};
        if (!iso_init(&iso, read_user_sector_from_source, &sctx,
                      src.tracks[0].total_frames, err, sizeof(err))) {
            st = fail_result(&local, TK_DISC_ERR_ISO_ERROR, 1, "%s", err);
        } else if (iso.volume_id[0] != '\0') {
            st = fail_result(&local, TK_DISC_ERR_WRONG_REVISION, 1,
                             "Unexpected ISO9660 volume ID '%s'", iso.volume_id);
        } else {
            TkIsoEntry e;
            const char *must_exist[4] = {
                "SYSTEM.CNF", "SLUS_007.52", "GAME.EXE", "PSXDATA/PRACTICE.BIN"
            };
            for (int k = 0; k < 4; ++k) {
                err[0] = '\0';
                if (!iso_find_path(&iso, must_exist[k], &e, err, sizeof(err)) || e.is_dir) {
                    st = fail_result(&local, TK_DISC_ERR_ISO_ERROR, 1,
                                     "Required ISO9660 file missing: %s", must_exist[k]);
                    break;
                }
            }
        }
    }

    disc_source_close(&src);

    if (st == TK_DISC_OK) {
        local.status = TK_DISC_OK;
        local.failing_track = 0;
        local.error_detail[0] = '\0';
    }
    if (out_result) *out_result = local;
    return st;
}

TkDiscStatus tk_disc_normalize_and_verify(const char *input_path_utf8,
                                          const char *out_dir_utf8,
                                          const char *libchdr_dll_utf8,
                                          TkDiscProgressFn progress_cb,
                                          void *progress_userdata,
                                          TkDiscVerifyResult *out_result) {
    TkDiscVerifyResult local;
    init_result(&local);

    TkDiscSource src;
    disc_source_init(&src);

    HANDLE h_out_bin = INVALID_HANDLE_VALUE;
    wchar_t *out_dir_w = NULL;
    wchar_t *bin_tmp_w = NULL;
    wchar_t *cue_tmp_w = NULL;
    wchar_t *bin_bak_w = NULL;
    wchar_t *bin_final_w = NULL;
    wchar_t *cue_final_w = NULL;
    uint8_t *chunk_buf = NULL;

    /* Validate out_dir_utf8 up front if writing canonical output */
    if (out_dir_utf8 && out_dir_utf8[0] != '\0') {
        if (!validate_host_path_safe(out_dir_utf8, local.error_detail, sizeof(local.error_detail))) {
            local.status = TK_DISC_ERR_UNSAFE_PATH;
            if (out_result) *out_result = local;
            return TK_DISC_ERR_UNSAFE_PATH;
        }
        out_dir_w = utf8_to_wide(out_dir_utf8);
        if (!out_dir_w) {
            fail_result(&local, TK_DISC_ERR_UNSAFE_PATH, 0, "Invalid UTF-8 output directory");
            if (out_result) *out_result = local;
            return TK_DISC_ERR_UNSAFE_PATH;
        }
    }

    TkDiscStatus st = open_disc_source(input_path_utf8, libchdr_dll_utf8, &src, &local);
    if (st == TK_DISC_OK) {
        st = validate_toc_and_geometry(&src, &local);
    }
    if (st != TK_DISC_OK) {
        goto cleanup;
    }

    /* Prepare staging output files if out_dir_utf8 is provided */
    if (out_dir_w) {
        if (!create_dirs_recursive_w(out_dir_w)) {
            st = fail_result(&local, TK_DISC_ERR_IO, 0, "Cannot create output directory: %s", out_dir_utf8);
            goto cleanup;
        }
        bin_final_w = join_path_w(out_dir_w, L"game.bin");
        cue_final_w = join_path_w(out_dir_w, L"game.cue");
        if (!bin_final_w || !cue_final_w) {
            st = fail_result(&local, TK_DISC_ERR_IO, 0, "Out of memory preparing output paths");
            goto cleanup;
        }
        unsigned long pid = (unsigned long)GetCurrentProcessId();
        DWORD last_err = 0;
        for (int attempt = 0; attempt < 16; ++attempt) {
            LARGE_INTEGER qpc;
            qpc.QuadPart = 0;
            QueryPerformanceCounter(&qpc);
            unsigned long seq = (unsigned long)InterlockedIncrement(&g_tmp_seq);
            wchar_t tmp_bin_name[128], tmp_cue_name[128], bak_bin_name[128];
            swprintf(tmp_bin_name, 128, L"game.bin.tmp.%lu.%llx.%lu",
                     pid, (unsigned long long)qpc.QuadPart, seq);
            swprintf(tmp_cue_name, 128, L"game.cue.tmp.%lu.%llx.%lu",
                     pid, (unsigned long long)qpc.QuadPart, seq);
            swprintf(bak_bin_name, 128, L"game.bin.bak.%lu.%llx.%lu",
                     pid, (unsigned long long)qpc.QuadPart, seq);

            free(bin_tmp_w); bin_tmp_w = join_path_w(out_dir_w, tmp_bin_name);
            free(cue_tmp_w); cue_tmp_w = join_path_w(out_dir_w, tmp_cue_name);
            free(bin_bak_w); bin_bak_w = join_path_w(out_dir_w, bak_bin_name);
            if (!bin_tmp_w || !cue_tmp_w || !bin_bak_w) {
                st = fail_result(&local, TK_DISC_ERR_IO, 0, "Out of memory preparing output paths");
                goto cleanup;
            }
            h_out_bin = CreateFileW(bin_tmp_w, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                                    CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            if (h_out_bin != INVALID_HANDLE_VALUE) break;
            last_err = GetLastError();
            if (last_err != ERROR_FILE_EXISTS) break;
        }
        if (h_out_bin == INVALID_HANDLE_VALUE) {
            st = fail_result(&local, TK_DISC_ERR_IO, 0,
                             "Cannot create temporary output BIN (Win32 error %lu)", (unsigned long)last_err);
            goto cleanup;
        }
    }

    chunk_buf = (uint8_t *)malloc((size_t)TK_STREAM_CHUNK_SECTORS * TK_RAW_SECTOR_SIZE);
    if (!chunk_buf) {
        st = fail_result(&local, TK_DISC_ERR_IO, 0, "Out of memory allocating stream buffer");
        goto cleanup;
    }

    /* Stream all 14 tracks: verify any stored silence pregap, decode/read stored payload
       (625,982,448 bytes across 266,149 sectors; Track 2's 150-frame PREGAP 00:02:00 is
       virtual in canonical game.bin + game.cue), hash per-track + full disc, optionally write BIN */
    TkSha256Ctx disc_sha256;
    TkSha1Ctx   disc_sha1;
    TkMd5Ctx    disc_md5;
    uint32_t    disc_crc = 0xFFFFFFFFu;
    sha256_init(&disc_sha256);
    sha1_init(&disc_sha1);
    md5_init(&disc_md5);

    uint64_t bytes_done = 0;
    uint64_t next_progress_bytes = 0;
    const char *stream_stage = out_dir_w ? "normalize" : "verify";

    for (int ti = 0; ti < TK_EXPECTED_TRACKS; ++ti) {
        const TkDiscTrack *tr = &src.tracks[ti];
        const TkExpectedTrack *ex = &kExpectedTracks[ti];

        if (progress_cb && !progress_cb(progress_userdata, tr->number, TK_EXPECTED_TRACKS,
                                        bytes_done, TK_EXPECTED_DISC_BYTES, stream_stage)) {
            st = fail_result(&local, TK_DISC_ERR_CANCELLED, tr->number, "Cancelled by caller");
            goto cleanup;
        }

        /* If input carries a stored pregap (e.g. INDEX 00/01 or PGTYPE:VAUDIO CHD),
           verify every pregap sector is pure digital silence before stripping to canonical PREGAP. */
        for (uint32_t ps = 0; ps < tr->stored_pregap; ++ps) {
            uint8_t pg_sec[TK_RAW_SECTOR_SIZE];
            st = disc_source_read_track_sector(&src, tr, tr->virtual_pregap + ps, pg_sec,
                                               local.error_detail, sizeof(local.error_detail));
            if (st != TK_DISC_OK) {
                local.status = st;
                local.failing_track = tr->number;
                goto cleanup;
            }
            if (!bytes_all_zero(pg_sec, TK_RAW_SECTOR_SIZE)) {
                st = fail_result(&local, TK_DISC_ERR_TRACK_HASH_MISMATCH, tr->number,
                                 "Track %d stored pregap sector %u is non-zero (expected digital silence)",
                                 tr->number, ps);
                goto cleanup;
            }
        }

        TkSha256Ctx tr_sha256;
        TkSha1Ctx   tr_sha1;
        TkMd5Ctx    tr_md5;
        uint32_t    tr_crc = 0xFFFFFFFFu;
        sha256_init(&tr_sha256);
        sha1_init(&tr_sha1);
        md5_init(&tr_md5);

        uint32_t payload_start_in_track = tr->virtual_pregap + tr->stored_pregap;
        uint32_t payload_frames = ex->stored_frames;
        uint32_t sec = 0;
        while (sec < payload_frames) {
            uint32_t batch = payload_frames - sec;
            if (batch > TK_STREAM_CHUNK_SECTORS) batch = TK_STREAM_CHUNK_SECTORS;

            size_t batch_bytes = (size_t)batch * TK_RAW_SECTOR_SIZE;
            uint32_t track_sec = payload_start_in_track + sec;

            /* Fast bulk read path for contiguous stored CUE sectors */
            if (!src.is_chd &&
                track_sec >= tr->virtual_pregap &&
                track_sec + batch <= tr->virtual_pregap + tr->stored_frames) {
                uint64_t off = ((uint64_t)tr->file_sector_start + (uint64_t)(track_sec - tr->virtual_pregap)) *
                               TK_RAW_SECTOR_SIZE;
                if (!read_all_handle(src.files[tr->file_index].handle, off, chunk_buf, batch_bytes)) {
                    st = fail_result(&local, TK_DISC_ERR_IO, tr->number,
                                     "Short read on track %d at sector %u", tr->number, sec);
                    goto cleanup;
                }
            } else {
                for (uint32_t b = 0; b < batch; ++b) {
                    st = disc_source_read_track_sector(&src, tr, track_sec + b,
                                                       chunk_buf + (size_t)b * TK_RAW_SECTOR_SIZE,
                                                       local.error_detail, sizeof(local.error_detail));
                    if (st != TK_DISC_OK) {
                        local.status = st;
                        local.failing_track = tr->number;
                        goto cleanup;
                    }
                }
            }

            sha256_update(&tr_sha256, chunk_buf, batch_bytes);
            sha1_update(&tr_sha1, chunk_buf, batch_bytes);
            md5_update(&tr_md5, chunk_buf, batch_bytes);
            tr_crc = crc32_update(tr_crc, chunk_buf, batch_bytes);

            sha256_update(&disc_sha256, chunk_buf, batch_bytes);
            sha1_update(&disc_sha1, chunk_buf, batch_bytes);
            md5_update(&disc_md5, chunk_buf, batch_bytes);
            disc_crc = crc32_update(disc_crc, chunk_buf, batch_bytes);

            if (h_out_bin != INVALID_HANDLE_VALUE) {
                if (!write_all_handle(h_out_bin, chunk_buf, batch_bytes)) {
                    st = fail_result(&local, TK_DISC_ERR_IO, tr->number,
                                     "Failed writing canonical BIN during track %d (Win32 error %lu)",
                                     tr->number, (unsigned long)GetLastError());
                    goto cleanup;
                }
            }

            sec += batch;
            bytes_done += (uint64_t)batch_bytes;
            if (progress_cb && bytes_done >= next_progress_bytes) {
                next_progress_bytes = bytes_done + TK_PROGRESS_STEP_BYTES;
                if (!progress_cb(progress_userdata, tr->number, TK_EXPECTED_TRACKS,
                                 bytes_done, TK_EXPECTED_DISC_BYTES, stream_stage)) {
                    st = fail_result(&local, TK_DISC_ERR_CANCELLED, tr->number, "Cancelled by caller");
                    goto cleanup;
                }
            }
        }

        char got_sha256[65], got_sha1[41], got_md5[33];
        sha256_final_hex(&tr_sha256, got_sha256);
        sha1_final_hex(&tr_sha1, got_sha1);
        md5_final_hex(&tr_md5, got_md5);
        tr_crc ^= 0xFFFFFFFFu;

        if (strcmp(got_sha256, ex->sha256) != 0 ||
            strcmp(got_sha1, ex->sha1) != 0 ||
            strcmp(got_md5, ex->md5) != 0 ||
            tr_crc != ex->crc32 ||
            (tr->number == 1 && tr_crc != TK_EXPECTED_T1_CRC32)) {
            st = fail_result(&local, TK_DISC_ERR_TRACK_HASH_MISMATCH, tr->number,
                             "Track %d checksum mismatch (got sha256=%s, expected %s)",
                             tr->number, got_sha256, ex->sha256);
            goto cleanup;
        }
    }

    /* Verify concatenated 625,982,448-byte raw disc digests */
    char got_disc_sha1[41], got_disc_md5[33];
    sha256_final_hex(&disc_sha256, local.disc_sha256);
    sha1_final_hex(&disc_sha1, got_disc_sha1);
    md5_final_hex(&disc_md5, got_disc_md5);
    disc_crc ^= 0xFFFFFFFFu;

    if (bytes_done != TK_EXPECTED_DISC_BYTES ||
        strcmp(local.disc_sha256, TK_EXPECTED_DISC_SHA256) != 0 ||
        strcmp(got_disc_sha1, TK_EXPECTED_DISC_SHA1) != 0 ||
        strcmp(got_disc_md5, TK_EXPECTED_DISC_MD5) != 0 ||
        disc_crc != TK_EXPECTED_DISC_CRC32) {
        st = fail_result(&local, TK_DISC_ERR_DISC_HASH_MISMATCH, 0,
                         "Concatenated disc checksum mismatch (got sha256=%s)", local.disc_sha256);
        goto cleanup;
    }

    /* Phase 3: Extract & verify all 15 ISO9660 files + PS-X EXE headers.
       When writing canonical output, verify directly against the written local copy
       (eliminates source-change races and catches write glitches). */
    if (progress_cb && !progress_cb(progress_userdata, TK_EXPECTED_TRACKS, TK_EXPECTED_TRACKS,
                                    bytes_done, TK_EXPECTED_DISC_BYTES, "iso")) {
        st = fail_result(&local, TK_DISC_ERR_CANCELLED, 0, "Cancelled by caller");
        goto cleanup;
    }

    if (h_out_bin != INVALID_HANDLE_VALUE) {
        if (!FlushFileBuffers(h_out_bin)) {
            st = fail_result(&local, TK_DISC_ERR_IO, 0, "Failed flushing canonical BIN");
            goto cleanup;
        }
        TkBinHandleSectorCtx bctx;
        bctx.handle = h_out_bin;
        bctx.max_sectors = kExpectedTracks[0].stored_frames;
        TkIsoReader iso;
        char err[256] = {0};
        if (!iso_init(&iso, read_user_sector_from_bin_handle, &bctx,
                      bctx.max_sectors, err, sizeof(err))) {
            st = fail_result(&local, TK_DISC_ERR_ISO_ERROR, 1, "%s", err);
            goto cleanup;
        }
        st = verify_iso_targets(&iso, &local);
        if (st != TK_DISC_OK) goto cleanup;
    } else {
        TkTrack1SectorCtx sctx;
        sctx.src = &src;
        TkIsoReader iso;
        char err[256] = {0};
        if (!iso_init(&iso, read_user_sector_from_source, &sctx,
                      src.tracks[0].total_frames, err, sizeof(err))) {
            st = fail_result(&local, TK_DISC_ERR_ISO_ERROR, 1, "%s", err);
            goto cleanup;
        }
        st = verify_iso_targets(&iso, &local);
        if (st != TK_DISC_OK) goto cleanup;
    }

    /* Phase 4: Atomically commit game.bin and game.cue if writing output */
    if (out_dir_w) {
        if (progress_cb && !progress_cb(progress_userdata, TK_EXPECTED_TRACKS, TK_EXPECTED_TRACKS,
                                        bytes_done, TK_EXPECTED_DISC_BYTES, "commit")) {
            st = fail_result(&local, TK_DISC_ERR_CANCELLED, 0, "Cancelled by caller");
            goto cleanup;
        }

        char cue_text[2048];
        size_t cue_len = build_canonical_cue_text(cue_text, sizeof(cue_text));
        if (cue_len == 0) {
            st = fail_result(&local, TK_DISC_ERR_IO, 0, "Failed formatting canonical CUE text");
            goto cleanup;
        }
        HANDLE h_out_cue = CreateFileW(cue_tmp_w, GENERIC_WRITE, 0, NULL,
                                       CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h_out_cue == INVALID_HANDLE_VALUE) {
            st = fail_result(&local, TK_DISC_ERR_IO, 0,
                             "Cannot create temporary output CUE (Win32 error %lu)", (unsigned long)GetLastError());
            goto cleanup;
        }
        bool cue_ok = write_all_handle(h_out_cue, (const uint8_t *)cue_text, cue_len) &&
                      FlushFileBuffers(h_out_cue);
        CloseHandle(h_out_cue);
        if (!cue_ok) {
            st = fail_result(&local, TK_DISC_ERR_IO, 0, "Failed writing canonical CUE");
            goto cleanup;
        }

        /* Close output BIN and all input handles before atomic rename (handles in-place normalize) */
        CloseHandle(h_out_bin);
        h_out_bin = INVALID_HANDLE_VALUE;
        disc_source_close(&src);

        /* Preserve prior game.bin so a failed game.cue commit can roll back cleanly */
        bool had_bin_bak = false;
        if (GetFileAttributesW(bin_final_w) != INVALID_FILE_ATTRIBUTES) {
            if (MoveFileExW(bin_final_w, bin_bak_w, MOVEFILE_REPLACE_EXISTING)) {
                had_bin_bak = true;
            }
        }

        if (!MoveFileExW(bin_tmp_w, bin_final_w, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DWORD gle = GetLastError();
            if (had_bin_bak) {
                MoveFileExW(bin_bak_w, bin_final_w, MOVEFILE_REPLACE_EXISTING);
            }
            st = fail_result(&local, TK_DISC_ERR_IO, 0,
                             "Failed committing game.bin (Win32 error %lu)", (unsigned long)gle);
            goto cleanup;
        }
        if (!MoveFileExW(cue_tmp_w, cue_final_w, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DWORD gle = GetLastError();
            if (had_bin_bak) {
                MoveFileExW(bin_bak_w, bin_final_w, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            } else {
                DeleteFileW(bin_final_w);
            }
            st = fail_result(&local, TK_DISC_ERR_IO, 0,
                             "Failed committing game.cue (Win32 error %lu)", (unsigned long)gle);
            goto cleanup;
        }
        if (had_bin_bak) {
            DeleteFileW(bin_bak_w);
        }
    }

    local.status = TK_DISC_OK;
    local.failing_track = 0;
    local.error_detail[0] = '\0';
    st = TK_DISC_OK;

cleanup:
    free(chunk_buf);
    if (h_out_bin != INVALID_HANDLE_VALUE) {
        CloseHandle(h_out_bin);
        h_out_bin = INVALID_HANDLE_VALUE;
    }
    if (st != TK_DISC_OK) {
        if (bin_tmp_w) DeleteFileW(bin_tmp_w);
        if (cue_tmp_w) DeleteFileW(cue_tmp_w);
    }
    free(out_dir_w);
    free(bin_tmp_w);
    free(cue_tmp_w);
    free(bin_bak_w);
    free(bin_final_w);
    free(cue_final_w);
    disc_source_close(&src);

    if (out_result) *out_result = local;
    return st;
}

TkDiscStatus tk_disc_extract_iso_file(const char *canonical_bin_utf8,
                                      const char *iso_path,
                                      uint8_t **out_buf,
                                      size_t *out_size,
                                      char *err_buf, size_t err_cap) {
    if (out_buf) *out_buf = NULL;
    if (out_size) *out_size = 0;
    if (err_buf && err_cap > 0) err_buf[0] = '\0';

    if (!out_buf || !out_size || !canonical_bin_utf8 || !iso_path || !iso_path[0]) {
        set_error_buf(err_buf, err_cap, "Invalid arguments to tk_disc_extract_iso_file");
        return TK_DISC_ERR_INVALID_FORMAT;
    }
    if (!validate_host_path_safe(canonical_bin_utf8, err_buf, err_cap)) {
        return TK_DISC_ERR_UNSAFE_PATH;
    }

    wchar_t *path_w = utf8_to_wide(canonical_bin_utf8);
    if (!path_w) {
        set_error_buf(err_buf, err_cap, "Invalid UTF-8 BIN path");
        return TK_DISC_ERR_UNSAFE_PATH;
    }

    HANDLE h = CreateFileW(path_w, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(path_w);
    if (h == INVALID_HANDLE_VALUE) {
        set_error_buf(err_buf, err_cap, "Cannot open canonical BIN: %s", canonical_bin_utf8);
        return TK_DISC_ERR_IO;
    }
    if (GetFileType(h) != FILE_TYPE_DISK) {
        CloseHandle(h);
        set_error_buf(err_buf, err_cap, "Canonical BIN is not a regular disk file");
        return TK_DISC_ERR_UNSAFE_PATH;
    }

    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(h, &fsz) || fsz.QuadPart <= 0 ||
        ((uint64_t)fsz.QuadPart % TK_RAW_SECTOR_SIZE) != 0) {
        CloseHandle(h);
        set_error_buf(err_buf, err_cap, "Canonical BIN size is empty or not a multiple of 2352 bytes");
        return TK_DISC_ERR_INVALID_FORMAT;
    }

    uint64_t secs64 = (uint64_t)fsz.QuadPart / TK_RAW_SECTOR_SIZE;
    if (secs64 > UINT32_MAX) {
        CloseHandle(h);
        set_error_buf(err_buf, err_cap, "Canonical BIN exceeds maximum sector count");
        return TK_DISC_ERR_INVALID_FORMAT;
    }

    TkBinHandleSectorCtx bctx;
    bctx.handle = h;
    bctx.max_sectors = (uint32_t)secs64;

    TkIsoReader iso;
    if (!iso_init(&iso, read_user_sector_from_bin_handle, &bctx, bctx.max_sectors, err_buf, err_cap)) {
        CloseHandle(h);
        return TK_DISC_ERR_ISO_ERROR;
    }

    TkIsoEntry entry;
    if (!iso_find_path(&iso, iso_path, &entry, err_buf, err_cap)) {
        CloseHandle(h);
        return TK_DISC_ERR_ISO_ERROR;
    }

    bool ok = iso_read_file_alloc(&iso, &entry, out_buf, out_size, err_buf, err_cap);
    CloseHandle(h);
    return ok ? TK_DISC_OK : TK_DISC_ERR_ISO_ERROR;
}
