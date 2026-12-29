#include "tk_pc_save.h"
#include "tk_memcard_safe.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <direct.h>
#include <io.h>
#include <process.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#endif

/* =========================================================================
 * Thread Synchronization (guards g_pc state and slot file I/O)
 * ========================================================================= */

#ifdef _WIN32
static INIT_ONCE g_pc_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_pc_lock;
static volatile LONG g_pc_tmp_seq = 0;

static BOOL CALLBACK pc_lock_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    InitializeCriticalSection(&g_pc_lock);
    return TRUE;
}

static void pc_lock(void) {
    InitOnceExecuteOnce(&g_pc_lock_once, pc_lock_init_cb, NULL, NULL);
    EnterCriticalSection(&g_pc_lock);
}

static void pc_unlock(void) {
    LeaveCriticalSection(&g_pc_lock);
}

static uint32_t pc_next_tmp_seq(void) {
    return (uint32_t)InterlockedIncrement(&g_pc_tmp_seq);
}
#else
static pthread_once_t g_pc_lock_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_pc_lock;
static uint32_t g_pc_tmp_seq = 0u;

static void pc_lock_init_cb(void) {
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_pc_lock, &attr);
    pthread_mutexattr_destroy(&attr);
}

static void pc_lock(void) {
    pthread_once(&g_pc_lock_once, pc_lock_init_cb);
    pthread_mutex_lock(&g_pc_lock);
}

static void pc_unlock(void) {
    pthread_mutex_unlock(&g_pc_lock);
}

static uint32_t pc_next_tmp_seq(void) {
    return __atomic_add_fetch(&g_pc_tmp_seq, 1u, __ATOMIC_RELAXED);
}
#endif

/* =========================================================================
 * Internal State
 * ========================================================================= */

typedef struct TkPcSaveState {
    bool                 initialized;
    bool                 enabled;
    bool                 auto_save;
    int32_t              active_slot; /* 1..3 */

    char                 data_dir[TK_PC_SAVE_PATH_MAX];
    bool                 has_custom_data_dir;

    TkPcSaveGuestIo      io;
    TkPcSaveUiCallbacks  ui;

    /* Cached 8 KiB guest save block so F1 Save/Load still works mid-match (GAME.EXE) */
    uint8_t              live_block[TK_PC_SAVE_BLOCK_SIZE];
    bool                 has_live_block;
    uint32_t             last_saved_payload_crc;
    bool                 has_last_saved_crc;
    uint32_t             left_crc;           /* the same, of the session before this one */
    bool                 has_left_crc;
    bool                 menu_has_run;
    bool                 owes_baseline;      /* a state was loaded in a fight: the menu's progress is the baseline once it stands */
    bool                 pending_apply_to_slus;
    int32_t              home_slot;    /* whose progress is in memory; 0 nobody's yet, -n: slot n could not be read */
    /* Deleting a slot is not a save of the progress in memory. Keep the two baselines separate. */
    bool                 emptied[TK_PC_SAVE_SLOT_COUNT];
    uint32_t             emptied_crc[TK_PC_SAVE_SLOT_COUNT];

    /* Session state for seamless SID 19 / SID 18 / SID 29 orchestration */
    bool                 boot_autoloaded;
    bool                 migrated_from_mcd;
    bool                 migration_attempted;
    bool                 sid18_latched;
    bool                 sid19_latched;
    bool                 sid29_latched;
    bool                 launch_latched;
    int32_t              prev_sid;
    bool                 prev_sid_valid;

    /* Counters */
    uint64_t             manual_save_count;
    uint64_t             manual_load_count;
    uint64_t             autosave_count;
    uint64_t             backup_recovery_count;
    uint64_t             sid19_bypasses;
    uint64_t             sid18_bypasses;
    uint64_t             sid29_intercepts;

    TkPcSaveSlotInfo     slots[TK_PC_SAVE_SLOT_COUNT];
} TkPcSaveState;

static TkPcSaveState g_pc;

/* =========================================================================
 * Little-Endian & CRC-32 Helpers
 * ========================================================================= */

static uint16_t pc_read_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t pc_read_le32(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int64_t pc_read_le64(const uint8_t *p) {
    uint64_t lo = (uint64_t)pc_read_le32(p);
    uint64_t hi = (uint64_t)pc_read_le32(p + 4);
    return (int64_t)(lo | (hi << 32));
}

static void pc_write_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void pc_write_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void pc_write_le64(uint8_t *p, int64_t v) {
    uint64_t u = (uint64_t)v;
    pc_write_le32(p, (uint32_t)(u & 0xFFFFFFFFu));
    pc_write_le32(p + 4, (uint32_t)((u >> 32) & 0xFFFFFFFFu));
}

uint32_t tk_pc_save_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    if (!data && len > 0u) {
        return 0u;
    }
    for (size_t i = 0u; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

/* Exact match for SLUS_007.52 checksum routine at 0x801A1F94 over 768 bytes */
uint32_t tk_pc_save_guest_checksum(const uint8_t buf[TK_PC_SAVE_GUEST_PAYLOAD_SIZE]) {
    if (!buf) {
        return 0u;
    }
    uint32_t acc = 0u;
    for (size_t i = 0u; i < (TK_PC_SAVE_GUEST_PAYLOAD_SIZE / 4u); ++i) {
        uint32_t w = (i == 128u) ? 0u : pc_read_le32(buf + i * 4u);
        acc ^= w;
        acc += w;
    }
    return acc;
}

static bool pc_str_ieq(const char *a, const char *b) {
    if (!a || !b) {
        return false;
    }
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

static bool pc_env_forces_disabled(void) {
    const char *v = getenv("TK_NATIVE_PC_SAVES");
    if (!v || !v[0]) {
        return false;
    }
    return pc_str_ieq(v, "0") || pc_str_ieq(v, "false") ||
           pc_str_ieq(v, "off") || pc_str_ieq(v, "no");
}

static void pc_copy_str(char *dst, size_t dst_cap, const char *src) {
    if (!dst || dst_cap == 0u) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= dst_cap) {
        n = dst_cap - 1u;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void pc_format_utc_time(int64_t ts, char out[32]) {
    if (ts <= 0) {
        pc_copy_str(out, 32u, "Empty");
        return;
    }
    time_t tt = (time_t)ts;
    struct tm tm_utc;
    memset(&tm_utc, 0, sizeof(tm_utc));
#ifdef _WIN32
    if (gmtime_s(&tm_utc, &tt) != 0) {
        pc_copy_str(out, 32u, "Saved");
        return;
    }
#else
    if (!gmtime_r(&tt, &tm_utc)) {
        pc_copy_str(out, 32u, "Saved");
        return;
    }
#endif
    (void)snprintf(out, 32u, "%04d-%02d-%02d %02d:%02d UTC",
                   tm_utc.tm_year + 1900,
                   tm_utc.tm_mon + 1,
                   tm_utc.tm_mday,
                   tm_utc.tm_hour,
                   tm_utc.tm_min);
}

/* =========================================================================
 * Portable UTF-8 Filesystem & Atomic Write Helpers
 * ========================================================================= */

#ifdef _WIN32
static wchar_t *pc_utf8_to_wide(const char *utf8) {
    if (!utf8 || !utf8[0]) {
        return NULL;
    }
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, NULL, 0);
    if (n <= 0) {
        return NULL;
    }
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, w, n) <= 0) {
        free(w);
        return NULL;
    }
    return w;
}

static FILE *pc_fopen_utf8(const char *path, const wchar_t *mode) {
    wchar_t *w = pc_utf8_to_wide(path);
    if (!w) {
        return NULL;
    }
    FILE *f = _wfopen(w, mode);
    free(w);
    return f;
}

/* A save copied back from a disc keeps this mark, and nothing could replace it. */
static bool pc_clear_read_only(const wchar_t *w) {
    const DWORD attrs = GetFileAttributesW(w);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY) != 0u &&
           SetFileAttributesW(w, attrs & ~(DWORD)FILE_ATTRIBUTE_READONLY);
}

static bool pc_delete_file_utf8(const char *path) {
    wchar_t *w = pc_utf8_to_wide(path);
    if (!w) {
        return false;
    }
    BOOL ok = DeleteFileW(w);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    if (err == ERROR_ACCESS_DENIED && pc_clear_read_only(w)) {
        ok = DeleteFileW(w);
    }
    free(w);
    return ok || err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
}
#else
static bool pc_delete_file_utf8(const char *path) {
    if (!path || !path[0]) {
        return false;
    }
    return unlink(path) == 0 || errno == ENOENT;
}
#endif

static bool pc_path_exists(const char *path) {
    if (!path || !path[0]) {
        return false;
    }
#ifdef _WIN32
    wchar_t *w = pc_utf8_to_wide(path);
    if (!w) {
        return false;
    }
    DWORD attrs = GetFileAttributesW(w);
    free(w);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0u;
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
#endif
}

static bool pc_mkdir_recursive(const char *dir) {
    if (!dir || !dir[0]) {
        return false;
    }
    char tmp[TK_PC_SAVE_PATH_MAX];
    size_t raw_len = strlen(dir);
    if (raw_len >= sizeof(tmp)) {
        return false;
    }
    memcpy(tmp, dir, raw_len + 1u);
    size_t len = raw_len;
#ifdef _WIN32
    for (size_t i = 0u; i < len; ++i) {
        if (tmp[i] == '/') {
            tmp[i] = '\\';
        }
    }
#endif
    while (len > 1u && (tmp[len - 1u] == '/' || tmp[len - 1u] == '\\')) {
        if (len == 3u && tmp[1] == ':') {
            break;
        }
        tmp[--len] = '\0';
    }

    size_t start_idx = 1u;
#ifdef _WIN32
    /* Skip UNC (\\server\share\) and extended (\\?\C:\ or \\?\UNC\server\share\) prefixes. */
    if (len >= 4u && tmp[0] == '\\' && tmp[1] == '\\') {
        if (tmp[2] == '?' && tmp[3] == '\\') {
            if (len >= 6u && tmp[5] == ':') {
                start_idx = 7u;
            } else {
                start_idx = 4u;
            }
        } else {
            size_t slashes = 0u;
            start_idx = 2u;
            while (start_idx < len && slashes < 2u) {
                if (tmp[start_idx] == '\\') {
                    slashes++;
                }
                start_idx++;
            }
        }
    }
#endif

    for (size_t i = start_idx; i < len; ++i) {
        if (tmp[i] == '/' || tmp[i] == '\\') {
            if (i == 2u && tmp[1] == ':') {
                continue;
            }
            char saved = tmp[i];
            tmp[i] = '\0';
#ifdef _WIN32
            wchar_t *w = pc_utf8_to_wide(tmp);
            if (w) {
                (void)CreateDirectoryW(w, NULL);
                free(w);
            }
#else
            (void)mkdir(tmp, 0755);
#endif
            tmp[i] = saved;
        }
    }
#ifdef _WIN32
    wchar_t *wfin = pc_utf8_to_wide(tmp);
    if (!wfin) {
        return false;
    }
    BOOL created = CreateDirectoryW(wfin, NULL);
    if (!created) {
        DWORD err = GetLastError();
        if (err != ERROR_ALREADY_EXISTS) {
            DWORD attrs = GetFileAttributesW(wfin);
            free(wfin);
            return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0u;
        }
        DWORD attrs = GetFileAttributesW(wfin);
        free(wfin);
        return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0u;
    }
    free(wfin);
#else
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        struct stat st;
        if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) {
            return false;
        }
    }
#endif
    return true;
}

static bool pc_sync_file(FILE *f) {
    if (!f) {
        return false;
    }
    if (fflush(f) != 0) {
        return false;
    }
#ifdef _WIN32
    int fd = _fileno(f);
    if (fd < 0) {
        return false;
    }
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    return FlushFileBuffers(h) != 0;
#else
    int fd = fileno(f);
    if (fd < 0) {
        return false;
    }
    return fsync(fd) == 0;
#endif
}

static bool pc_atomic_replace(const char *src_tmp, const char *dst_path) {
    if (!src_tmp || !dst_path) {
        return false;
    }
#ifdef _WIN32
    wchar_t *ws = pc_utf8_to_wide(src_tmp);
    wchar_t *wd = pc_utf8_to_wide(dst_path);
    if (!ws || !wd) {
        free(ws);
        free(wd);
        return false;
    }
    bool ok = false;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (MoveFileExW(ws, wd, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            ok = true;
            break;
        }
        DWORD err = GetLastError();
        if (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED) {
            break;
        }
        if (err == ERROR_ACCESS_DENIED && pc_clear_read_only(wd)) {
            continue;
        }
        Sleep(10u * (DWORD)(attempt + 1));
    }
    free(ws);
    free(wd);
    return ok;
#else
    if (rename(src_tmp, dst_path) != 0) {
        return false;
    }
    const char *slash = strrchr(dst_path, '/');
    if (slash && slash > dst_path) {
        char dir_buf[TK_PC_SAVE_PATH_MAX];
        size_t dlen = (size_t)(slash - dst_path);
        if (dlen < sizeof(dir_buf)) {
            memcpy(dir_buf, dst_path, dlen);
            dir_buf[dlen] = '\0';
            int dfd = open(dir_buf, O_RDONLY);
            if (dfd >= 0) {
                (void)fsync(dfd);
                close(dfd);
            }
        }
    }
    return true;
#endif
}

static bool pc_write_file_atomic_simple(const char *path,
                                        const uint8_t *data,
                                        size_t len) {
    char tmp_path[TK_PC_SAVE_PATH_MAX];
#ifdef _WIN32
    unsigned long pid = (unsigned long)_getpid();
#else
    unsigned long pid = (unsigned long)getpid();
#endif
    uint32_t seq = pc_next_tmp_seq();
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%lu.%u", path, pid, (unsigned)seq);
    if (n <= 0 || (size_t)n >= sizeof(tmp_path)) {
        return false;
    }
#ifdef _WIN32
    FILE *f = pc_fopen_utf8(tmp_path, L"wb");
#else
    FILE *f = fopen(tmp_path, "wb");
#endif
    if (!f) {
        return false;
    }
    bool ok = (fwrite(data, 1u, len, f) == len) && pc_sync_file(f);
    if (fclose(f) != 0) {
        ok = false;
    }
    if (!ok) {
        (void)pc_delete_file_utf8(tmp_path);
        return false;
    }
    if (!pc_atomic_replace(tmp_path, path)) {
        (void)pc_delete_file_utf8(tmp_path);
        return false;
    }
    return true;
}

typedef enum PcRead { PC_READ_OK, PC_READ_BAD, PC_READ_HELD /* by another program: says nothing about the content */ } PcRead;

static PcRead pc_read_once(const char *path, uint8_t *out, size_t expected_len) {
    if (!path || !out) {
        return PC_READ_BAD;
    }
    errno = 0;
#ifdef _WIN32
    FILE *f = pc_fopen_utf8(path, L"rb");
#else
    FILE *f = fopen(path, "rb");
#endif
    if (!f) {
        return errno == EACCES ? PC_READ_HELD : PC_READ_BAD;
    }
#ifdef _WIN32
    if (_fseeki64(f, 0, SEEK_END) != 0) {
        (void)fclose(f);
        return PC_READ_BAD;
    }
    long long fsz = _ftelli64(f);
    if (fsz < 0 || (uint64_t)fsz != (uint64_t)expected_len) {
        (void)fclose(f);
        return PC_READ_BAD;
    }
    if (_fseeki64(f, 0, SEEK_SET) != 0) {
        (void)fclose(f);
        return PC_READ_BAD;
    }
#else
    if (fseeko(f, 0, SEEK_END) != 0) {
        (void)fclose(f);
        return PC_READ_BAD;
    }
    off_t fsz = ftello(f);
    if (fsz < 0 || (uint64_t)fsz != (uint64_t)expected_len) {
        (void)fclose(f);
        return PC_READ_BAD;
    }
    if (fseeko(f, 0, SEEK_SET) != 0) {
        (void)fclose(f);
        return PC_READ_BAD;
    }
#endif
    bool ok = (fread(out, 1u, expected_len, f) == expected_len);
    const bool held = !ok && errno == EACCES;
    (void)fclose(f);
    return ok ? PC_READ_OK : held ? PC_READ_HELD : PC_READ_BAD;
}

/* Backup and cloud programs hold a file for a moment: wait_ms is how long to wait for it. */
static PcRead pc_read_exact_file(const char *path, uint8_t *out, size_t expected_len, int wait_ms) {
    PcRead r = pc_read_once(path, out, expected_len);
#ifdef _WIN32
    for (; r == PC_READ_HELD && wait_ms > 0; wait_ms -= 50) {
        Sleep(50u);
        r = pc_read_once(path, out, expected_len);
    }
#else
    (void)wait_ms;
#endif
    return r;
}

/* =========================================================================
 * Path Resolution
 * ========================================================================= */

static void pc_resolve_base_data_dir(char *out_buf, size_t out_cap) {
    if (g_pc.has_custom_data_dir && g_pc.data_dir[0] != '\0') {
        pc_copy_str(out_buf, out_cap, g_pc.data_dir);
        return;
    }
    const char *env_dir = getenv("TK_DATA_DIR");
    if (!env_dir || !env_dir[0]) {
        env_dir = getenv("THRILL_KILL_DATA_DIR");
    }
    if (env_dir && env_dir[0]) {
        pc_copy_str(out_buf, out_cap, env_dir);
        return;
    }
    pc_copy_str(out_buf, out_cap, ".");
}

static bool pc_get_saves_dir_checked_locked(char *out_buf, size_t out_cap) {
    if (!out_buf || out_cap == 0u) {
        return false;
    }
    char base[TK_PC_SAVE_PATH_MAX];
    pc_resolve_base_data_dir(base, sizeof(base));
    size_t len = strlen(base);
    while (len > 1u && (base[len - 1u] == '/' || base[len - 1u] == '\\')) {
        if (len == 3u && base[1] == ':') {
            break;
        }
        base[--len] = '\0';
    }
    int n = snprintf(out_buf, out_cap, "%s/saves", base);
    if (n <= 0 || (size_t)n >= out_cap) {
        out_buf[0] = '\0';
        return false;
    }
    return true;
}

void tk_pc_save_get_saves_dir(char *out_buf, size_t out_cap) {
    if (!out_buf || out_cap == 0u) {
        return;
    }
    pc_lock();
    (void)pc_get_saves_dir_checked_locked(out_buf, out_cap);
    pc_unlock();
}

static bool pc_build_slot_paths(int32_t slot,
                                char *out_primary, size_t primary_cap,
                                char *out_bak, size_t bak_cap) {
    if (slot < 1 || slot > TK_PC_SAVE_SLOT_COUNT) {
        return false;
    }
    char dir[TK_PC_SAVE_PATH_MAX];
    if (!pc_get_saves_dir_checked_locked(dir, sizeof(dir))) {
        return false;
    }
    if (out_primary && primary_cap > 0u) {
        int n = snprintf(out_primary, primary_cap, "%s/slot%d.tksave", dir, (int)slot);
        if (n <= 0 || (size_t)n >= primary_cap) {
            return false;
        }
    }
    if (out_bak && bak_cap > 0u) {
        int n = snprintf(out_bak, bak_cap, "%s/slot%d.tksave.bak", dir, (int)slot);
        if (n <= 0 || (size_t)n >= bak_cap) {
            return false;
        }
    }
    return true;
}

/* =========================================================================
 * Progress Summary & Container Serialization ("TKSV" v1)
 * ========================================================================= */

static uint32_t pc_popcount32(uint32_t x) {
    uint32_t c = 0u;
    while (x != 0u) {
        x &= (x - 1u);
        c++;
    }
    return c;
}

static void pc_summarize_guest_block(const uint8_t block[TK_PC_SAVE_BLOCK_SIZE],
                                     uint32_t *out_unlock_mask,
                                     uint32_t *out_unlock_count,
                                     uint32_t *out_difficulty,
                                     char out_summary[TK_PC_SAVE_SUMMARY_MAX]) {
    static const char *const k_difficulty[4] = { "Easy", "Medium", "Hard", "Very Hard" };
    const uint8_t *p = block + 512u;
    /* what a new game does not have: 10 movies, 3 fighters, 2 arenas */
    const uint32_t unlock_word = (uint32_t)(pc_read_le16(p + 6u) & 0x3FFu) |
                                 (uint32_t)((pc_read_le16(p + 8u) >> 8) & 7u) << 10 |
                                 (uint32_t)((pc_read_le16(p + 10u) >> 8) & 3u) << 13;
    const uint32_t diff = pc_read_le32(p + 204u);
    const uint32_t unlock_cnt = pc_popcount32(unlock_word);
    const char *const diff_name = diff < 4u ? k_difficulty[diff] : "";

    *out_unlock_mask = unlock_word;
    *out_unlock_count = unlock_cnt;
    *out_difficulty = diff;
    if (unlock_cnt > 0u) {
        (void)snprintf(out_summary, TK_PC_SAVE_SUMMARY_MAX, "%u Unlock%s%s%s",
                       unlock_cnt, unlock_cnt == 1u ? "" : "s", diff_name[0] ? ", " : "", diff_name);
    } else if (diff_name[0] != '\0') {
        (void)snprintf(out_summary, TK_PC_SAVE_SUMMARY_MAX, "Saved (%s)", diff_name);
    } else {
        pc_copy_str(out_summary, TK_PC_SAVE_SUMMARY_MAX, "Saved Profile");
    }
}

static void pc_encode_container(uint8_t out_file[TK_PC_SAVE_FILE_SIZE],
                                int32_t slot,
                                const uint8_t block[TK_PC_SAVE_BLOCK_SIZE],
                                const char *guest_filename,
                                const char *label,
                                uint32_t flags,
                                int64_t timestamp_utc) {
    memset(out_file, 0, TK_PC_SAVE_FILE_SIZE);

    uint32_t unlock_mask = 0u, unlock_cnt = 0u, diff = 0u;
    char summary[TK_PC_SAVE_SUMMARY_MAX];
    pc_summarize_guest_block(block, &unlock_mask, &unlock_cnt, &diff, summary);
    if (unlock_cnt > 0u) {
        flags |= TK_PC_SAVE_FLAG_HAS_UNLOCKS;
    }

    const uint32_t payload_crc = tk_pc_save_crc32(block, TK_PC_SAVE_BLOCK_SIZE);

    out_file[0] = (uint8_t)TK_PC_SAVE_MAGIC_0;
    out_file[1] = (uint8_t)TK_PC_SAVE_MAGIC_1;
    out_file[2] = (uint8_t)TK_PC_SAVE_MAGIC_2;
    out_file[3] = (uint8_t)TK_PC_SAVE_MAGIC_3;
    pc_write_le32(out_file + 4u, TK_PC_SAVE_VERSION);
    pc_write_le32(out_file + 8u, TK_PC_SAVE_HEADER_SIZE);
    pc_write_le32(out_file + 12u, TK_PC_SAVE_BLOCK_SIZE);
    pc_write_le32(out_file + 16u, payload_crc);
    pc_write_le32(out_file + 20u, 0u); /* header_crc32 computed last */
    pc_write_le64(out_file + 24u, timestamp_utc);
    pc_write_le32(out_file + 32u, flags);
    pc_write_le32(out_file + 36u, unlock_mask);
    pc_write_le32(out_file + 40u, unlock_cnt);
    pc_write_le32(out_file + 44u, 0u);
    pc_write_le32(out_file + 48u, diff);

    const char *gname = (guest_filename && guest_filename[0])
                            ? guest_filename
                            : TK_PC_SAVE_DEFAULT_GUEST_NAME;
    pc_copy_str((char *)(out_file + 52u), TK_PC_SAVE_GUEST_NAME_MAX, gname);

    char default_label[TK_PC_SAVE_LABEL_MAX];
    (void)snprintf(default_label, sizeof(default_label), "Slot %d", (int)slot);
    const char *eff_label = (label && label[0]) ? label : default_label;
    pc_copy_str((char *)(out_file + 76u), TK_PC_SAVE_LABEL_MAX, eff_label);
    pc_copy_str((char *)(out_file + 140u), TK_PC_SAVE_SUMMARY_MAX, summary);

    const uint32_t hdr_crc = tk_pc_save_crc32(out_file, TK_PC_SAVE_HEADER_SIZE);
    pc_write_le32(out_file + 20u, hdr_crc);

    memcpy(out_file + TK_PC_SAVE_HEADER_SIZE, block, TK_PC_SAVE_BLOCK_SIZE);
}

static bool pc_decode_container(const uint8_t in_file[TK_PC_SAVE_FILE_SIZE],
                                int32_t slot,
                                const char *path,
                                uint8_t *opt_out_block,
                                TkPcSaveSlotInfo *out_info) {
    if (!in_file) {
        return false;
    }
    if (in_file[0] != (uint8_t)TK_PC_SAVE_MAGIC_0 ||
        in_file[1] != (uint8_t)TK_PC_SAVE_MAGIC_1 ||
        in_file[2] != (uint8_t)TK_PC_SAVE_MAGIC_2 ||
        in_file[3] != (uint8_t)TK_PC_SAVE_MAGIC_3) {
        return false;
    }
    const uint32_t version = pc_read_le32(in_file + 4u);
    const uint32_t hdr_size = pc_read_le32(in_file + 8u);
    const uint32_t pay_size = pc_read_le32(in_file + 12u);
    if (version != TK_PC_SAVE_VERSION ||
        hdr_size != TK_PC_SAVE_HEADER_SIZE ||
        pay_size != TK_PC_SAVE_BLOCK_SIZE) {
        return false;
    }

    const uint32_t stored_pay_crc = pc_read_le32(in_file + 16u);
    const uint32_t stored_hdr_crc = pc_read_le32(in_file + 20u);

    uint8_t hdr_copy[TK_PC_SAVE_HEADER_SIZE];
    memcpy(hdr_copy, in_file, TK_PC_SAVE_HEADER_SIZE);
    pc_write_le32(hdr_copy + 20u, 0u);
    if (tk_pc_save_crc32(hdr_copy, TK_PC_SAVE_HEADER_SIZE) != stored_hdr_crc) {
        return false;
    }

    const uint8_t *payload = in_file + TK_PC_SAVE_HEADER_SIZE;
    if (tk_pc_save_crc32(payload, TK_PC_SAVE_BLOCK_SIZE) != stored_pay_crc) {
        return false;
    }

    if (opt_out_block) {
        memcpy(opt_out_block, payload, TK_PC_SAVE_BLOCK_SIZE);
    }

    if (out_info) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->slot = slot;
        out_info->occupied = true;
        out_info->corrupt = false;
        out_info->timestamp_utc = pc_read_le64(in_file + 24u);
        const uint32_t flags = pc_read_le32(in_file + 32u);
        out_info->migrated_from_mcd = (flags & TK_PC_SAVE_FLAG_MIGRATED_MCD) != 0u;
        out_info->auto_saved = (flags & TK_PC_SAVE_FLAG_AUTO_SAVED) != 0u;
        out_info->payload_crc32 = stored_pay_crc;
        /* from the progress itself: older versions counted other things into the header */
        pc_summarize_guest_block(payload, &out_info->unlocked_mask, &out_info->unlocked_count,
                                 &out_info->difficulty, out_info->summary);
        out_info->has_unlocked_data = out_info->unlocked_count > 0u;

        char tmp_gname[TK_PC_SAVE_GUEST_NAME_MAX];
        memcpy(tmp_gname, in_file + 52u, TK_PC_SAVE_GUEST_NAME_MAX - 1u);
        tmp_gname[TK_PC_SAVE_GUEST_NAME_MAX - 1u] = '\0';
        pc_copy_str(out_info->guest_filename, sizeof(out_info->guest_filename), tmp_gname);

        char tmp_label[TK_PC_SAVE_LABEL_MAX];
        memcpy(tmp_label, in_file + 76u, TK_PC_SAVE_LABEL_MAX - 1u);
        tmp_label[TK_PC_SAVE_LABEL_MAX - 1u] = '\0';
        pc_copy_str(out_info->label, sizeof(out_info->label), tmp_label);

        pc_format_utc_time(out_info->timestamp_utc, out_info->timestamp_str);
        if (path) {
            pc_copy_str(out_info->path, sizeof(out_info->path), path);
        }
    }
    return true;
}

static void pc_fill_empty_slot_info(int32_t slot, const char *path, TkPcSaveSlotInfo *out) {
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->slot = slot;
    out->occupied = false;
    (void)snprintf(out->label, sizeof(out->label), "Slot %d", (int)slot);
    pc_copy_str(out->summary, sizeof(out->summary), "Empty");
    pc_copy_str(out->timestamp_str, sizeof(out->timestamp_str), "Empty");
    if (path) {
        pc_copy_str(out->path, sizeof(out->path), path);
    }
}

/* =========================================================================
 * Public Lifecycle & Configuration
 * ========================================================================= */

static void pc_ensure_init_locked(void) {
    if (g_pc.initialized) {
        return;
    }
    const TkPcSaveGuestIo saved_io = g_pc.io;
    const TkPcSaveUiCallbacks saved_ui = g_pc.ui;
    const bool had_custom_dir = g_pc.has_custom_data_dir;
    char saved_dir[TK_PC_SAVE_PATH_MAX];
    memcpy(saved_dir, g_pc.data_dir, sizeof(saved_dir));

    memset(&g_pc, 0, sizeof(g_pc));
    g_pc.enabled = true;
    g_pc.auto_save = true;
    g_pc.active_slot = 1;
    g_pc.io = saved_io;
    g_pc.ui = saved_ui;
    if (had_custom_dir) {
        memcpy(g_pc.data_dir, saved_dir, sizeof(g_pc.data_dir));
        g_pc.has_custom_data_dir = true;
    }
    g_pc.initialized = true;
}

void tk_pc_save_init(void) {
    pc_lock();
    if (!g_pc.initialized) {
        pc_ensure_init_locked();
        tk_pc_save_refresh_all_slots();
    }
    pc_unlock();
}

void tk_pc_save_reset_session(void) {
    pc_lock();
    if (!g_pc.initialized) {
        pc_ensure_init_locked();
        tk_pc_save_refresh_all_slots();
        pc_unlock();
        return;
    }
    g_pc.boot_autoloaded = false;
    g_pc.sid18_latched = false;
    g_pc.sid19_latched = false;
    g_pc.sid29_latched = false;
    g_pc.launch_latched = false;
    /* Keep the home slot and deletions: after an online match the game goes on without a boot. */
    g_pc.prev_sid = 0;
    g_pc.prev_sid_valid = false;
    g_pc.pending_apply_to_slus = false;
    g_pc.has_live_block = false;
    if (g_pc.has_last_saved_crc) {
        g_pc.left_crc = g_pc.last_saved_payload_crc;
        g_pc.has_left_crc = true;
    }
    g_pc.has_last_saved_crc = false;
    g_pc.last_saved_payload_crc = 0u;
    g_pc.sid19_bypasses = 0u;
    g_pc.sid18_bypasses = 0u;
    g_pc.sid29_intercepts = 0u;
    tk_pc_save_refresh_all_slots();
    pc_unlock();
}

void tk_pc_save_set_data_dir(const char *data_dir) {
    pc_lock();
    pc_ensure_init_locked();
    if (strcmp(g_pc.data_dir, data_dir ? data_dir : "") != 0) {
        memset(g_pc.emptied, 0, sizeof(g_pc.emptied));
    }
    if (data_dir && data_dir[0]) {
        pc_copy_str(g_pc.data_dir, sizeof(g_pc.data_dir), data_dir);
        g_pc.has_custom_data_dir = true;
    } else {
        g_pc.data_dir[0] = '\0';
        g_pc.has_custom_data_dir = false;
    }
    g_pc.migration_attempted = false;
    tk_pc_save_refresh_all_slots();
    pc_unlock();
}

void tk_pc_save_set_enabled(bool enabled) {
    pc_lock();
    pc_ensure_init_locked();
    g_pc.enabled = enabled;
    pc_unlock();
}

bool tk_pc_save_is_enabled(void) {
    pc_lock();
    pc_ensure_init_locked();
    bool en = g_pc.enabled && !pc_env_forces_disabled();
    pc_unlock();
    return en;
}

void tk_pc_save_set_auto_save(bool auto_save) {
    pc_lock();
    pc_ensure_init_locked();
    g_pc.auto_save = auto_save;
    pc_unlock();
}

bool tk_pc_save_set_active_slot(int32_t slot) {
    pc_lock();
    pc_ensure_init_locked();
    if (slot < 1 || slot > TK_PC_SAVE_SLOT_COUNT) {
        pc_unlock();
        return false;
    }
    g_pc.active_slot = slot;
    pc_unlock();
    return true;
}

int32_t tk_pc_save_get_active_slot(void) {
    pc_lock();
    pc_ensure_init_locked();
    int32_t slot = g_pc.active_slot;
    pc_unlock();
    if (slot < 1 || slot > TK_PC_SAVE_SLOT_COUNT) {
        return 1;
    }
    return slot;
}

static int32_t pc_autosave_slot_locked(void) {
    const int32_t active = tk_pc_save_get_active_slot();
    const TkPcSaveSlotInfo *info = &g_pc.slots[active - 1];
    if (g_pc.home_slot == 0 || (!info->occupied && !info->corrupt)) {
        return active;
    }
    return g_pc.home_slot > 0 ? g_pc.home_slot : 0;
}

int32_t tk_pc_save_get_autosave_slot(void) {
    pc_lock();
    pc_ensure_init_locked();
    const int32_t slot = pc_autosave_slot_locked();
    pc_unlock();
    return slot;
}

void tk_pc_save_set_guest_io(const TkPcSaveGuestIo *io) {
    pc_lock();
    pc_ensure_init_locked();
    if (io) {
        g_pc.io = *io;
    } else {
        memset(&g_pc.io, 0, sizeof(g_pc.io));
    }
    pc_unlock();
}

void tk_pc_save_set_ui_callbacks(const TkPcSaveUiCallbacks *cbs) {
    pc_lock();
    pc_ensure_init_locked();
    if (cbs) {
        g_pc.ui = *cbs;
    } else {
        memset(&g_pc.ui, 0, sizeof(g_pc.ui));
    }
    pc_unlock();
}

/* =========================================================================
 * Atomic Slot File Read / Write / Recovery / Delete
 * ========================================================================= */

/* What could not be read as a save is set aside, not lost: it may come from a newer version. */
static void pc_keep_damaged(const char *primary_path) {
    char kept[TK_PC_SAVE_PATH_MAX];
    const int n = snprintf(kept, sizeof(kept), "%s.damaged", primary_path);
    if (n > 0 && (size_t)n < sizeof(kept)) {
        (void)pc_atomic_replace(primary_path, kept);
    }
}

TkPcSaveResult tk_pc_save_write_slot_raw(int32_t slot,
                                         const uint8_t block[TK_PC_SAVE_BLOCK_SIZE],
                                         const char *guest_filename,
                                         const char *label,
                                         uint32_t flags) {
    if (slot < 1 || slot > TK_PC_SAVE_SLOT_COUNT) {
        return TK_PC_SAVE_ERR_SLOT_RANGE;
    }
    if (!block) {
        return TK_PC_SAVE_ERR_INVALID_ARG;
    }

    pc_lock();
    pc_ensure_init_locked();

    char saves_dir[TK_PC_SAVE_PATH_MAX];
    if (!pc_get_saves_dir_checked_locked(saves_dir, sizeof(saves_dir)) ||
        !pc_mkdir_recursive(saves_dir)) {
        pc_unlock();
        return TK_PC_SAVE_ERR_IO;
    }

    char primary_path[TK_PC_SAVE_PATH_MAX];
    char bak_path[TK_PC_SAVE_PATH_MAX];
    if (!pc_build_slot_paths(slot, primary_path, sizeof(primary_path),
                             bak_path, sizeof(bak_path))) {
        pc_unlock();
        return TK_PC_SAVE_ERR_IO;
    }

    /* Rotate existing VALID primary to .bak atomically before overwriting primary */
    if (pc_path_exists(primary_path)) {
        uint8_t prev_buf[TK_PC_SAVE_FILE_SIZE];
        const PcRead was = pc_read_exact_file(primary_path, prev_buf, TK_PC_SAVE_FILE_SIZE, 200);
        const bool good = was == PC_READ_OK && pc_decode_container(prev_buf, slot, primary_path, NULL, NULL);
        if (was == PC_READ_HELD ||
            (good && !pc_write_file_atomic_simple(bak_path, prev_buf, TK_PC_SAVE_FILE_SIZE))) {
            pc_unlock();
            return TK_PC_SAVE_ERR_IO;
        }
        if (!good) {
            pc_keep_damaged(primary_path);
        }
    }

    uint8_t encoded[TK_PC_SAVE_FILE_SIZE];
    const int64_t now_utc = (int64_t)time(NULL);
    pc_encode_container(encoded, slot, block, guest_filename, label, flags, now_utc);

    if (!pc_write_file_atomic_simple(primary_path, encoded, TK_PC_SAVE_FILE_SIZE)) {
        pc_unlock();
        return TK_PC_SAVE_ERR_IO;
    }

    /* Refresh cached slot info */
    g_pc.emptied[slot - 1] = false;
    TkPcSaveSlotInfo info;
    if (pc_decode_container(encoded, slot, primary_path, NULL, &info)) {
        g_pc.slots[slot - 1] = info;
    }
    pc_unlock();
    return TK_PC_SAVE_OK;
}

static TkPcSaveResult pc_load_slot_internal_locked(int32_t slot,
                                                   uint8_t *opt_out_block,
                                                   TkPcSaveSlotInfo *out_info,
                                                   bool allow_repair_primary) {
    pc_ensure_init_locked();
    if (slot < 1 || slot > TK_PC_SAVE_SLOT_COUNT) {
        return TK_PC_SAVE_ERR_SLOT_RANGE;
    }

    char primary_path[TK_PC_SAVE_PATH_MAX];
    char bak_path[TK_PC_SAVE_PATH_MAX];
    if (!pc_build_slot_paths(slot, primary_path, sizeof(primary_path),
                             bak_path, sizeof(bak_path))) {
        return TK_PC_SAVE_ERR_IO;
    }

    const bool primary_exists = pc_path_exists(primary_path);
    const bool bak_exists = pc_path_exists(bak_path);
    if (!primary_exists && !bak_exists) {
        TkPcSaveSlotInfo empty_info;
        pc_fill_empty_slot_info(slot, primary_path, &empty_info);
        g_pc.slots[slot - 1] = empty_info;
        if (out_info) {
            *out_info = empty_info;
        }
        return TK_PC_SAVE_ERR_EMPTY;
    }

    uint8_t raw[TK_PC_SAVE_FILE_SIZE];
    TkPcSaveSlotInfo info;

    /* 1. Try primary file. Looking at it does not wait: that is the menu, or a debug client. */
    const int wait_ms = allow_repair_primary ? 1000 : 0;
    const PcRead primary = primary_exists ? pc_read_exact_file(primary_path, raw, TK_PC_SAVE_FILE_SIZE, wait_ms) : PC_READ_BAD;
    if (primary == PC_READ_OK &&
        pc_decode_container(raw, slot, primary_path, opt_out_block, &info)) {
        g_pc.slots[slot - 1] = info;
        if (out_info) {
            *out_info = info;
        }
        return TK_PC_SAVE_OK;
    }

    /* 2. Automatic .bak recovery when primary is missing, corrupt, or truncated */
    const PcRead backup = bak_exists ? pc_read_exact_file(bak_path, raw, TK_PC_SAVE_FILE_SIZE, wait_ms) : PC_READ_BAD;
    if (backup == PC_READ_OK &&
        pc_decode_container(raw, slot, primary_path, opt_out_block, &info)) {
        info.recovered_from_backup = true;
        info.unreadable = primary == PC_READ_HELD;      /* the newer save is still there: hands off */
        if (allow_repair_primary && !info.unreadable) {
            g_pc.backup_recovery_count++;
            if (primary_exists) {
                pc_keep_damaged(primary_path);
            }
            (void)pc_write_file_atomic_simple(primary_path, raw, TK_PC_SAVE_FILE_SIZE);
        }
        g_pc.slots[slot - 1] = info;
        if (out_info) {
            *out_info = info;
        }
        return TK_PC_SAVE_OK;
    }

    /* 3. Both primary and backup unusable */
    pc_fill_empty_slot_info(slot, primary_path, &info);
    info.corrupt = true;
    info.unreadable = primary == PC_READ_HELD || backup == PC_READ_HELD;
    pc_copy_str(info.summary, sizeof(info.summary), info.unreadable ? "Cannot be read" : "Corrupt Save");
    g_pc.slots[slot - 1] = info;
    if (out_info) {
        *out_info = info;
    }
    return info.unreadable ? TK_PC_SAVE_ERR_IO : TK_PC_SAVE_ERR_CORRUPT;
}

TkPcSaveResult tk_pc_save_read_slot_raw(int32_t slot,
                                        uint8_t out_block[TK_PC_SAVE_BLOCK_SIZE],
                                        TkPcSaveSlotInfo *out_info) {
    if (!out_block) {
        return TK_PC_SAVE_ERR_INVALID_ARG;
    }
    pc_lock();
    TkPcSaveResult res = pc_load_slot_internal_locked(slot, out_block, out_info, true);
    pc_unlock();
    return res;
}

TkPcSaveResult tk_pc_save_inspect_slot(int32_t slot, TkPcSaveSlotInfo *out_info) {
    pc_lock();
    /* Strictly read-only inspection: never writes/repairs files on disk from UI/TCP threads. */
    TkPcSaveResult res = pc_load_slot_internal_locked(slot, NULL, out_info, false);
    pc_unlock();
    return res;
}

bool tk_pc_save_peek_slot(int32_t slot, TkPcSaveSlotInfo *out_info) {
    if (!out_info || slot < 1 || slot > TK_PC_SAVE_SLOT_COUNT) {
        return false;
    }
    pc_lock();
    const bool known = g_pc.initialized;
    if (known) {
        *out_info = g_pc.slots[slot - 1];
    }
    pc_unlock();
    return known;
}

/* Next to Slot 1 once the player has deleted it: the old memory card is not taken over again. */
static bool pc_card_mark_path(char *out, size_t cap) {
    char primary[TK_PC_SAVE_PATH_MAX], bak[TK_PC_SAVE_PATH_MAX];
    if (!pc_build_slot_paths(1, primary, sizeof(primary), bak, sizeof(bak))) {
        return false;
    }
    const int n = snprintf(out, cap, "%s.deleted", primary);
    return n > 0 && (size_t)n < cap;
}

TkPcSaveResult tk_pc_save_delete_slot(int32_t slot) {
    if (slot < 1 || slot > TK_PC_SAVE_SLOT_COUNT) {
        return TK_PC_SAVE_ERR_SLOT_RANGE;
    }

    pc_lock();
    pc_ensure_init_locked();

    char primary_path[TK_PC_SAVE_PATH_MAX];
    char bak_path[TK_PC_SAVE_PATH_MAX];
    if (!pc_build_slot_paths(slot, primary_path, sizeof(primary_path),
                             bak_path, sizeof(bak_path))) {
        pc_unlock();
        return TK_PC_SAVE_ERR_IO;
    }

    /* Before the save goes: without the mark an old memory card would bring it back at the next start. */
    if (slot == 1 && (pc_path_exists(primary_path) || pc_path_exists(bak_path))) {
        static const uint8_t note[] = "Slot 1 was deleted by hand. An old memory card is not copied into it again.\n";
        char mark[TK_PC_SAVE_PATH_MAX];
        if (!pc_card_mark_path(mark, sizeof(mark)) ||
            (!pc_path_exists(mark) && !pc_write_file_atomic_simple(mark, note, sizeof(note) - 1u))) {
            pc_unlock();
            return TK_PC_SAVE_ERR_IO;
        }
    }

    /* Delete backup FIRST so a failure cannot leave .bak resurrecting a deleted primary. */
    if (pc_path_exists(bak_path) && !pc_delete_file_utf8(bak_path)) {
        pc_unlock();
        return TK_PC_SAVE_ERR_IO;
    }
    if (pc_path_exists(primary_path) && !pc_delete_file_utf8(primary_path)) {
        pc_unlock();
        return TK_PC_SAVE_ERR_IO;
    }

    char kept[TK_PC_SAVE_PATH_MAX];
    const int n = snprintf(kept, sizeof(kept), "%s.damaged", primary_path);
    if (n > 0 && (size_t)n < sizeof(kept)) {
        (void)pc_delete_file_utf8(kept);
    }

    TkPcSaveSlotInfo empty_info;
    pc_fill_empty_slot_info(slot, primary_path, &empty_info);
    g_pc.slots[slot - 1] = empty_info;
    g_pc.emptied[slot - 1] = true;
    /* Quitting must not refill this slot with changes made before Delete. In a
     * match or during a queued load the live block is the snapshot we'd save. */
    if (g_pc.has_last_saved_crc && !g_pc.pending_apply_to_slus) {
        uint8_t current[TK_PC_SAVE_BLOCK_SIZE];
        (void)tk_pc_save_pack_from_guest(current);
    }
    g_pc.emptied_crc[slot - 1] = g_pc.has_live_block
        ? tk_pc_save_crc32(g_pc.live_block, TK_PC_SAVE_GUEST_PAYLOAD_SIZE) : g_pc.last_saved_payload_crc;
    pc_unlock();
    return TK_PC_SAVE_OK;
}

void tk_pc_save_refresh_all_slots(void) {
    pc_lock();
    if (!g_pc.initialized) {
        pc_unlock();
        return;
    }
    for (int32_t s = 1; s <= TK_PC_SAVE_SLOT_COUNT; ++s) {
        (void)pc_load_slot_internal_locked(s, NULL, &g_pc.slots[s - 1], false);
    }
    pc_unlock();
}

/* =========================================================================
 * Silent One-Time Read-Only Migration from Legacy card1.mcd
 * ========================================================================= */

static bool pc_extract_tk_block_from_mcd(const uint8_t *mcd_image,
                                         size_t size,
                                         uint8_t out_block[TK_PC_SAVE_BLOCK_SIZE],
                                         char out_guest_name[TK_PC_SAVE_GUEST_NAME_MAX]) {
    if (!mcd_image || size != TK_MC_IMAGE_SIZE) {
        return false;
    }
    /* Strict safety: NEVER trust or touch corrupt/unformatted card images! */
    TkMcInspection insp;
    const TkMcState st = tk_memcard_classify_image(mcd_image, size, &insp);
    if (st != TK_MC_VALID && st != TK_MC_FULL) {
        return false;
    }

    const size_t prefix_len = strlen(TK_PC_SAVE_GUEST_PREFIX);
    for (int slot = 1; slot <= 15; ++slot) {
        const uint8_t *dir = mcd_image + (size_t)slot * 128u;
        if (dir[0] != 0x51u) {
            continue;
        }
        char fname[24];
        memcpy(fname, dir + 10u, 20u);
        fname[20] = '\0';
        if (strncmp(fname, TK_PC_SAVE_GUEST_PREFIX, prefix_len) != 0) {
            continue;
        }
        const uint8_t *blk = mcd_image + (size_t)slot * TK_PC_SAVE_BLOCK_SIZE;
        if (blk[0] != 'S' || blk[1] != 'C') {
            continue;
        }
        const uint32_t stored_ck = pc_read_le32(blk + 512u);
        const uint32_t calc_ck = tk_pc_save_guest_checksum(blk);
        if (stored_ck != calc_ck) {
            continue;
        }
        memcpy(out_block, blk, TK_PC_SAVE_BLOCK_SIZE);
        if (out_guest_name) {
            pc_copy_str(out_guest_name, TK_PC_SAVE_GUEST_NAME_MAX, fname);
        }
        return true;
    }
    return false;
}

bool tk_pc_save_try_migrate_mcd_image(const uint8_t *mcd_image, size_t size) {
    if (!tk_pc_save_is_enabled()) {
        return false;
    }
    uint8_t block[TK_PC_SAVE_BLOCK_SIZE];
    char fname[TK_PC_SAVE_GUEST_NAME_MAX];
    if (!pc_extract_tk_block_from_mcd(mcd_image, size, block, fname)) {
        return false;
    }

    /* Check and publish under one lock. A damaged slot is not an empty one, and a slot the player deleted
     * stays empty: the engine hands the card over again at every start. */
    char mark[TK_PC_SAVE_PATH_MAX];
    pc_lock();
    const bool migrated = tk_pc_save_is_enabled() &&
        !(pc_card_mark_path(mark, sizeof(mark)) && pc_path_exists(mark)) &&
        tk_pc_save_inspect_slot(1, NULL) == TK_PC_SAVE_ERR_EMPTY &&
        tk_pc_save_write_slot_raw(1, block, fname, "Slot 1",
                                  TK_PC_SAVE_FLAG_MIGRATED_MCD) == TK_PC_SAVE_OK;
    if (migrated) g_pc.migrated_from_mcd = true;
    pc_unlock();
    return migrated;
}

bool tk_pc_save_try_migrate_mcd_file(const char *mcd_path) {
    if (!mcd_path || !mcd_path[0] || !tk_pc_save_is_enabled()) {
        return false;
    }
    /* Never overwrite an existing Slot 1 save */
    if (tk_pc_save_inspect_slot(1, NULL) != TK_PC_SAVE_ERR_EMPTY) {
        return false;
    }
    if (!pc_path_exists(mcd_path)) {
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc(TK_MC_IMAGE_SIZE);
    if (!buf) {
        return false;
    }
    bool ok = false;
    if (pc_read_exact_file(mcd_path, buf, TK_MC_IMAGE_SIZE, 0) == PC_READ_OK) {
        ok = tk_pc_save_try_migrate_mcd_image(buf, TK_MC_IMAGE_SIZE);
    }
    free(buf);
    return ok;
}

static void pc_auto_discover_and_migrate_mcd(void) {
    if (g_pc.migration_attempted || !tk_pc_save_is_enabled()) {
        return;
    }
    g_pc.migration_attempted = true;

    if (tk_pc_save_inspect_slot(1, NULL) != TK_PC_SAVE_ERR_EMPTY) {
        return;
    }

    char base[TK_PC_SAVE_PATH_MAX];
    pc_resolve_base_data_dir(base, sizeof(base));

    char cand[TK_PC_SAVE_PATH_MAX];
    const char *env_prof = getenv("TK_PROFILE");
    if (env_prof && env_prof[0] && strcmp(env_prof, "default") != 0 &&
        strchr(env_prof, '/') == NULL && strchr(env_prof, '\\') == NULL &&
        strstr(env_prof, "..") == NULL) {
        (void)snprintf(cand, sizeof(cand), "%s/profiles/%s/cards/tk-us-19981013-uncensored/slot0/card.mcr",
                       base, env_prof);
        if (tk_pc_save_try_migrate_mcd_file(cand)) return;
        (void)snprintf(cand, sizeof(cand), "%s/profiles/%s/tk-us-19981013-uncensored/card1.mcd",
                       base, env_prof);
        if (tk_pc_save_try_migrate_mcd_file(cand)) return;
    }

    const char *rel_candidates[] = {
        "saves/card1.mcd",
        "card1.mcd",
        "memcards/card1.mcd",
        "profiles/default/cards/tk-us-19981013-uncensored/slot0/card.mcr",
        "profiles/default/tk-us-19981013-uncensored/card1.mcd",
        "card.mcr"
    };
    for (size_t i = 0u; i < sizeof(rel_candidates) / sizeof(rel_candidates[0]); ++i) {
        (void)snprintf(cand, sizeof(cand), "%s/%s", base, rel_candidates[i]);
        if (tk_pc_save_try_migrate_mcd_file(cand)) {
            return;
        }
    }
}

bool tk_pc_save_mirror_from_mcd_image(const uint8_t *mcd_image, size_t size) {
    if (!tk_pc_save_is_enabled()) {
        return false;
    }
    uint8_t block[TK_PC_SAVE_BLOCK_SIZE];
    char fname[TK_PC_SAVE_GUEST_NAME_MAX];
    if (!pc_extract_tk_block_from_mcd(mcd_image, size, block, fname)) {
        return false;
    }

    pc_lock();
    if (!tk_pc_save_is_enabled() || g_pc.pending_apply_to_slus) {
        pc_unlock();
        return false;
    }
    const int32_t slot = pc_autosave_slot_locked();
    const TkPcSaveResult res = tk_pc_save_write_slot_raw(slot, block, fname, NULL, 0u);
    if (res == TK_PC_SAVE_OK) {
        g_pc.home_slot = slot;
        memcpy(g_pc.live_block, block, TK_PC_SAVE_BLOCK_SIZE);
        g_pc.has_live_block = true;
        g_pc.last_saved_payload_crc = tk_pc_save_crc32(block, TK_PC_SAVE_GUEST_PAYLOAD_SIZE);
        g_pc.has_last_saved_crc = true;
    }
    pc_unlock();
    return res == TK_PC_SAVE_OK;
}

/* =========================================================================
 * Guest RAM Pack / Unpack (Exact SLUS_007.52 Layout: 0x801A1FC8 / 0x801A21D8)
 * ========================================================================= */

static void pc_guest_read_bytes(uint32_t va, uint8_t *dst, size_t len) {
    for (size_t i = 0u; i < len; ++i) {
        dst[i] = g_pc.io.read_byte(va + (uint32_t)i);
    }
}

static void pc_guest_write_bytes(uint32_t va, const uint8_t *src, size_t len) {
    for (size_t i = 0u; i < len; ++i) {
        g_pc.io.write_byte(va + (uint32_t)i, src[i]);
    }
}

bool tk_pc_save_menu_has_run(void) {
    pc_lock();
    const bool ran = g_pc.menu_has_run;
    pc_unlock();
    return ran;
}

bool tk_pc_save_is_slus_resident(void) {
    if (!g_pc.io.read_word || !g_pc.io.read_byte) {
        return false;
    }
    /* GAME.EXE leaves parts of the menu program standing while it reuses the
     * records' memory: the marks below then sit over garbage. */
    if (g_pc.io.menu_program_active && !g_pc.io.menu_program_active()) {
        return false;
    }
    if (g_pc.io.read_word(TK_SLUS_SAVE_ENTRY_VA) != TK_SLUS_SAVE_ENTRY_WORD0) {
        return false;
    }
    const uint8_t s0 = g_pc.io.read_byte(TK_SLUS_SAVE_BUF_VA + 0u);
    const uint8_t s1 = g_pc.io.read_byte(TK_SLUS_SAVE_BUF_VA + 1u);
    return (s0 == (uint8_t)'S' && s1 == (uint8_t)'C');
}

void tk_pc_save_note_pad_layout(uint32_t player, uint32_t kind) {
    if (player > 3u || kind > 4u) return;
    pc_lock();
    if (g_pc.has_live_block) {
        uint8_t *t8 = g_pc.live_block + 512u;
        pc_write_le32(t8 + 188u + 4u * player, kind);
        pc_write_le32(t8, 0u);
        pc_write_le32(t8, tk_pc_save_guest_checksum(g_pc.live_block));
    }
    pc_unlock();
}

bool tk_pc_save_pack_from_guest(uint8_t out_block[TK_PC_SAVE_BLOCK_SIZE]) {
    if (!out_block || !tk_pc_save_is_slus_resident() || !g_pc.io.read_half) {
        return false;
    }

    memset(out_block, 0, TK_PC_SAVE_BLOCK_SIZE);

    /* Preserve genuine 512-byte SC header + 3-frame save icon from guest 0x801D347C */
    pc_guest_read_bytes(TK_SLUS_SAVE_BUF_VA, out_block, 512u);

    uint8_t *t8 = out_block + 512u;
    const uint32_t gp = TK_SLUS_SAVE_GP_BASE;

    /* Exact field-for-field pack matching SLUS_007.52 @ 0x801A1FC8 */
    pc_write_le16(t8 + 4u,  g_pc.io.read_half(gp + 268u));
    pc_write_le16(t8 + 6u,  g_pc.io.read_half(gp + 274u));
    pc_write_le16(t8 + 8u,  g_pc.io.read_half(gp + 270u));
    pc_write_le16(t8 + 10u, g_pc.io.read_half(gp + 272u));

    pc_guest_read_bytes(TK_SLUS_SAVE_REC1_VA,  t8 + 12u,  40u);
    pc_guest_read_bytes(TK_SLUS_SAVE_REC2_VA,  t8 + 52u,  88u);
    pc_guest_read_bytes(TK_SLUS_SAVE_CTRL_VA,  t8 + 140u, 48u);
    pc_guest_read_bytes(TK_SLUS_SAVE_FLAGS_VA, t8 + 188u, 16u);

    pc_write_le32(t8 + 204u, g_pc.io.read_word(gp + 252u));
    pc_write_le32(t8 + 208u, g_pc.io.read_word(TK_SLUS_SAVE_UNLOCK_BITS_VA));
    pc_write_le32(t8 + 212u, (uint32_t)(int32_t)(int16_t)g_pc.io.read_half(gp + 284u));
    pc_write_le32(t8 + 216u, g_pc.io.read_word(gp + 244u));
    pc_write_le32(t8 + 220u, g_pc.io.read_word(gp + 248u));
    pc_write_le32(t8 + 224u, g_pc.io.read_word(gp + 0u));
    pc_write_le32(t8 + 228u, (uint32_t)(int32_t)(int16_t)g_pc.io.read_half(gp + 276u));
    pc_write_le32(t8 + 232u, (uint32_t)(int32_t)(int16_t)g_pc.io.read_half(gp + 278u));
    pc_write_le32(t8 + 236u, (uint32_t)(int32_t)(int16_t)g_pc.io.read_half(gp + 280u));
    pc_write_le32(t8 + 240u, (uint32_t)(int32_t)(int16_t)g_pc.io.read_half(gp + 282u));
    pc_write_le32(t8 + 244u, g_pc.io.read_word(gp + 264u));

    /* Compute & store Thrill Kill 768-byte guest checksum at +512 */
    pc_write_le32(t8 + 0u, 0u);
    const uint32_t ck = tk_pc_save_guest_checksum(out_block);
    pc_write_le32(t8 + 0u, ck);

    memcpy(g_pc.live_block, out_block, TK_PC_SAVE_BLOCK_SIZE);
    g_pc.has_live_block = true;
    return true;
}

bool tk_pc_save_unpack_to_guest(const uint8_t in_block[TK_PC_SAVE_BLOCK_SIZE]) {
    if (!in_block || !tk_pc_save_is_slus_resident() ||
        !g_pc.io.write_byte || !g_pc.io.write_half || !g_pc.io.write_word) {
        return false;
    }

    const uint8_t *t4 = in_block + 512u;
    const uint32_t gp = TK_SLUS_SAVE_GP_BASE;

    /* Copy full 768-byte save buffer into 0x801D347C (keeping valid SC header if in_block has it) */
    if (in_block[0] == (uint8_t)'S' && in_block[1] == (uint8_t)'C') {
        pc_guest_write_bytes(TK_SLUS_SAVE_BUF_VA, in_block, TK_PC_SAVE_GUEST_PAYLOAD_SIZE);
    } else {
        pc_guest_write_bytes(TK_SLUS_SAVE_BUF_VA + 512u, t4, 256u);
    }

    /* Exact field-for-field unpack matching SLUS_007.52 @ 0x801A21D8 */
    g_pc.io.write_half(gp + 268u, pc_read_le16(t4 + 4u));
    g_pc.io.write_half(gp + 274u, pc_read_le16(t4 + 6u));
    g_pc.io.write_half(gp + 270u, pc_read_le16(t4 + 8u));
    g_pc.io.write_half(gp + 272u, pc_read_le16(t4 + 10u));

    pc_guest_write_bytes(TK_SLUS_SAVE_REC1_VA,  t4 + 12u,  40u);
    pc_guest_write_bytes(TK_SLUS_SAVE_REC2_VA,  t4 + 52u,  88u);
    pc_guest_write_bytes(TK_SLUS_SAVE_CTRL_VA,  t4 + 140u, 48u);
    pc_guest_write_bytes(TK_SLUS_SAVE_FLAGS_VA, t4 + 188u, 16u);

    g_pc.io.write_word(gp + 252u, pc_read_le32(t4 + 204u));
    g_pc.io.write_word(TK_SLUS_SAVE_UNLOCK_BITS_VA, pc_read_le32(t4 + 208u));
    g_pc.io.write_half(gp + 284u, pc_read_le16(t4 + 212u));
    g_pc.io.write_word(gp + 244u, pc_read_le32(t4 + 216u));
    g_pc.io.write_word(gp + 248u, pc_read_le32(t4 + 220u));
    g_pc.io.write_word(gp + 0u,   pc_read_le32(t4 + 224u));
    g_pc.io.write_half(gp + 276u, pc_read_le16(t4 + 228u));
    g_pc.io.write_half(gp + 278u, pc_read_le16(t4 + 232u));
    g_pc.io.write_half(gp + 280u, pc_read_le16(t4 + 236u));
    g_pc.io.write_half(gp + 282u, pc_read_le16(t4 + 240u));
    g_pc.io.write_word(gp + 264u, pc_read_le32(t4 + 244u));

    if (in_block != g_pc.live_block) {
        memcpy(g_pc.live_block, in_block, TK_PC_SAVE_BLOCK_SIZE);
    }
    g_pc.has_live_block = true;
    g_pc.last_saved_payload_crc = tk_pc_save_crc32(in_block, TK_PC_SAVE_GUEST_PAYLOAD_SIZE);
    g_pc.has_last_saved_crc = true;
    g_pc.pending_apply_to_slus = false;
    return true;
}

/* =========================================================================
 * High-Level Player Save / Load Actions
 * ========================================================================= */

static void pc_emit_toast(const char *msg, double sec) {
    if (!msg || !msg[0]) {
        return;
    }
    TkPcSaveUiCallbacks ui_copy;
    pc_lock();
    ui_copy = g_pc.ui;
    pc_unlock();
    if (ui_copy.show_toast) {
        ui_copy.show_toast(msg, sec);
    }
}

static void pc_emit_open_panel(void) {
    TkPcSaveUiCallbacks ui_copy;
    pc_lock();
    ui_copy = g_pc.ui;
    pc_unlock();
    if (ui_copy.open_save_load_panel) {
        ui_copy.open_save_load_panel();
    }
}

typedef enum {
    PC_MANUAL_SLOT, PC_AUTO_SLOT,      /* a specific slot was requested */
    PC_AFTER_MATCH, PC_IF_DIRTY        /* choose where the running progress belongs */
} PcSaveRequest;

static bool pc_should_autosave_locked(uint32_t crc, bool after_match, int32_t *slot) {
    *slot = pc_autosave_slot_locked();
    const bool dirty = !g_pc.has_last_saved_crc || crc != g_pc.last_saved_payload_crc;
    if (*slot == 0) return after_match || dirty; /* report an unreadable slot on a real save attempt */

    const int i = *slot - 1;
    if (!g_pc.emptied[i]) {
        /* A newly selected empty slot has nothing of this progress yet. */
        return after_match || dirty || (g_pc.home_slot != 0 && *slot != g_pc.home_slot);
    }
    /* During an online session the local snapshot can be unavailable at Delete.
     * Returning to the unchanged local game must still leave the slot empty. */
    if (crc != g_pc.emptied_crc[i]) return dirty;

    /* Changes pending before another slot was deleted belong to the original
     * slot. Never refill either deleted slot just by returning from a match. */
    if (!dirty || !g_pc.home_slot || (g_pc.home_slot > 0 && g_pc.emptied[g_pc.home_slot - 1])) return false;
    *slot = g_pc.home_slot > 0 ? g_pc.home_slot : 0;
    return true;
}

static TkPcSaveResult pc_save(int32_t slot, PcSaveRequest request) {
    const bool choose_slot = request == PC_AFTER_MATCH || request == PC_IF_DIRTY;
    const bool is_autosave = request != PC_MANUAL_SLOT;
    pc_lock();
    pc_ensure_init_locked();
    if (!g_pc.enabled || pc_env_forces_disabled()) {
        pc_unlock();
        return request == PC_IF_DIRTY ? TK_PC_SAVE_OK : TK_PC_SAVE_ERR_DISABLED;
    }
    if (!choose_slot && (slot < 1 || slot > TK_PC_SAVE_SLOT_COUNT)) {
        pc_unlock();
        return TK_PC_SAVE_ERR_SLOT_RANGE;
    }
    /* The SC header is resident before boot has restored progress. Only
     * compare against a known baseline, never against a queued load. */
    if (request == PC_IF_DIRTY && (!g_pc.auto_save || !g_pc.has_last_saved_crc || g_pc.pending_apply_to_slus)) {
        pc_unlock();
        return TK_PC_SAVE_OK;
    }

    uint8_t block[TK_PC_SAVE_BLOCK_SIZE];
    if (!g_pc.pending_apply_to_slus && tk_pc_save_pack_from_guest(block)) {
        /* Fresh snapshot captured directly from live SLUS_007.52 RAM */
    } else if (g_pc.has_live_block) {
        memcpy(block, g_pc.live_block, TK_PC_SAVE_BLOCK_SIZE);
    } else {
        /* Never destroy an existing save slot with a blank zeroed block before SLUS is ready. */
        pc_unlock();
        return request == PC_IF_DIRTY ? TK_PC_SAVE_OK : TK_PC_SAVE_ERR_GUEST_NOT_READY;
    }

    /* Decide and write from the same snapshot, with no intervening slot change. */
    const uint32_t crc = tk_pc_save_crc32(block, TK_PC_SAVE_GUEST_PAYLOAD_SIZE);
    if (choose_slot && !pc_should_autosave_locked(crc, request == PC_AFTER_MATCH, &slot)) {
        pc_unlock();
        return TK_PC_SAVE_OK;
    }
    if (slot == 0) {
        const int32_t held = -g_pc.home_slot;
        pc_unlock();
        char msg[96];
        (void)snprintf(msg, sizeof(msg), "Not saved: Slot %d could not be read. Load it or save by hand.", (int)held);
        pc_emit_toast(msg, 5.0);
        return TK_PC_SAVE_ERR_IO;
    }

    const uint32_t flags = is_autosave ? TK_PC_SAVE_FLAG_AUTO_SAVED : 0u;
    const TkPcSaveResult res = tk_pc_save_write_slot_raw(slot, block,
                                                         TK_PC_SAVE_DEFAULT_GUEST_NAME,
                                                         NULL, flags);
    char toast_msg[96];
    double toast_sec = 0.0;
    toast_msg[0] = '\0';
    if (res == TK_PC_SAVE_OK) {
        g_pc.last_saved_payload_crc = crc;
        g_pc.has_last_saved_crc = true;
        g_pc.home_slot = slot;
        if (is_autosave) {
            g_pc.autosave_count++;
            (void)snprintf(toast_msg, sizeof(toast_msg), "Auto-saved to Slot %d", (int)slot);
            toast_sec = 2.2;
        } else {
            g_pc.manual_save_count++;
            (void)snprintf(toast_msg, sizeof(toast_msg), "Saved to Slot %d", (int)slot);
            toast_sec = 2.5;
        }
    } else if (is_autosave) {       /* by hand, the menu says it */
        (void)snprintf(toast_msg, sizeof(toast_msg), "Auto-save to Slot %d failed: %s", (int)slot, tk_pc_save_result_str(res));
        toast_sec = 5.0;
    }
    pc_unlock();
    if (toast_msg[0] != '\0') {
        pc_emit_toast(toast_msg, toast_sec);
    }
    return res;
}

TkPcSaveResult tk_pc_save_save_slot(int32_t slot, bool is_autosave) {
    return pc_save(slot, is_autosave ? PC_AUTO_SLOT : PC_MANUAL_SLOT);
}

TkPcSaveResult tk_pc_save_load_slot(int32_t slot) {
    if (!tk_pc_save_is_enabled()) {
        return TK_PC_SAVE_ERR_DISABLED;
    }
    if (slot < 1 || slot > TK_PC_SAVE_SLOT_COUNT) {
        return TK_PC_SAVE_ERR_SLOT_RANGE;
    }

    uint8_t block[TK_PC_SAVE_BLOCK_SIZE];
    TkPcSaveSlotInfo info;
    pc_lock();
    TkPcSaveResult res = pc_load_slot_internal_locked(slot, block, &info, true);
    if (res == TK_PC_SAVE_OK && info.unreadable) {
        res = TK_PC_SAVE_ERR_IO;        /* asked for by hand: better again in a moment than the older backup */
    }
    if (res != TK_PC_SAVE_OK) {
        pc_unlock();
        return res;
    }

    memcpy(g_pc.live_block, block, TK_PC_SAVE_BLOCK_SIZE);
    g_pc.has_live_block = true;
    g_pc.last_saved_payload_crc = tk_pc_save_crc32(block, TK_PC_SAVE_GUEST_PAYLOAD_SIZE);
    g_pc.has_last_saved_crc = true;

    if (!tk_pc_save_unpack_to_guest(block)) {
        /* Currently in GAME.EXE or before SLUS init: defer apply until SLUS is resident */
        g_pc.pending_apply_to_slus = true;
    } else {
        /* User explicitly loaded a slot into live SLUS: prevent boot autoload from clobbering it */
        g_pc.boot_autoloaded = true;
    }

    g_pc.home_slot = slot;
    g_pc.manual_load_count++;
    pc_unlock();

    char msg[64];
    (void)snprintf(msg, sizeof(msg), "Loaded Slot %d", (int)slot);
    pc_emit_toast(msg, 2.5);
    return TK_PC_SAVE_OK;
}

TkPcSaveResult tk_pc_save_save_active(bool is_autosave) {
    return is_autosave ? pc_save(0, PC_AFTER_MATCH) : tk_pc_save_save_slot(tk_pc_save_get_active_slot(), false);
}

/* =========================================================================
 * Seamless SLUS_007.52 VBlank Orchestration (SID 19, SID 18, SID 29, Options)
 * ========================================================================= */

static void pc_perform_boot_autoload(void) {
    char toast_msg[96];
    double toast_sec = 5.0;
    toast_msg[0] = '\0';

    pc_lock();
    if (g_pc.boot_autoloaded) {
        pc_unlock();
        return;
    }
    pc_auto_discover_and_migrate_mcd();

    const int32_t slot = tk_pc_save_get_active_slot();
    uint8_t block[TK_PC_SAVE_BLOCK_SIZE];
    TkPcSaveSlotInfo info = {0};
    const TkPcSaveResult res = pc_load_slot_internal_locked(slot, block, &info, true);
    if (res == TK_PC_SAVE_OK) {
        (void)tk_pc_save_unpack_to_guest(block);
        if (info.recovered_from_backup) {
            (void)snprintf(toast_msg, sizeof(toast_msg), "Slot %d %s: its backup is loaded", (int)slot,
                           info.unreadable ? "could not be read" : "was damaged");
        } else {
            (void)snprintf(toast_msg, sizeof(toast_msg), "Loaded Slot %d", (int)slot);
            toast_sec = 2.2;
        }
    } else {
        if (res != TK_PC_SAVE_ERR_EMPTY) {
            (void)snprintf(toast_msg, sizeof(toast_msg), "Slot %d %s: nothing is loaded", (int)slot,
                           info.unreadable ? "could not be read" : "is damaged");
        }
        /* Fresh empty slot: capture clean baseline snapshot so dirty detection is accurate */
        if (tk_pc_save_pack_from_guest(block)) {
            g_pc.last_saved_payload_crc = tk_pc_save_crc32(block, TK_PC_SAVE_GUEST_PAYLOAD_SIZE);
            g_pc.has_last_saved_crc = true;
        }
    }
    g_pc.boot_autoloaded = true;
    g_pc.home_slot = info.unreadable ? -slot : slot;
    pc_unlock();

    if (toast_msg[0] != '\0') {
        pc_emit_toast(toast_msg, toast_sec);
    }
}

void tk_pc_save_on_slus_entered(bool returned_from_game) {
    pc_lock();
    pc_ensure_init_locked();
    g_pc.sid18_latched = false;
    g_pc.sid19_latched = false;
    g_pc.sid29_latched = false;
    g_pc.prev_sid_valid = false;
    if (!returned_from_game) {
        g_pc.boot_autoloaded = false;
    }
    pc_unlock();
}

void tk_pc_save_on_savestate_loaded(bool slus_resident) {
    pc_lock();
    pc_ensure_init_locked();
    g_pc.sid18_latched = false;
    g_pc.sid19_latched = false;
    g_pc.sid29_latched = false;
    g_pc.launch_latched = false;
    g_pc.prev_sid_valid = false;
    g_pc.pending_apply_to_slus = false;
    g_pc.has_live_block = false;
    g_pc.has_left_crc = false;
    g_pc.left_crc = 0u;
    g_pc.has_last_saved_crc = false;
    g_pc.last_saved_payload_crc = 0u;
    g_pc.owes_baseline = true;
    if (slus_resident && g_pc.io.read_word && tk_pc_save_is_slus_resident()) {
        const int32_t boot_timer = (int32_t)g_pc.io.read_word(TK_SLUS_SAVE_BOOT_TIMER_VA);
        g_pc.boot_autoloaded = (boot_timer < 0);
        if (boot_timer < 0) {
            /* Re-baseline CRC from the restored RAM so an options exit or clean
             * shutdown does not silently overwrite home_slot with savestate data. */
            uint8_t block[TK_PC_SAVE_BLOCK_SIZE];
            if (tk_pc_save_pack_from_guest(block)) {
                g_pc.last_saved_payload_crc = tk_pc_save_crc32(block, TK_PC_SAVE_GUEST_PAYLOAD_SIZE);
                g_pc.has_last_saved_crc = true;
            }
        }
    } else {
        g_pc.boot_autoloaded = false;
    }
    pc_unlock();
}

void tk_pc_save_on_vblank(bool slus_active) {
    pc_lock();
    pc_ensure_init_locked();
    if (slus_active && tk_pc_save_is_slus_resident()) g_pc.menu_has_run = true;      /* also with PC saves off */
    if (!slus_active || !g_pc.enabled || pc_env_forces_disabled()) {
        pc_unlock();
        return;
    }
    if (!tk_pc_save_is_slus_resident() || !g_pc.io.read_word) {
        pc_unlock();
        return;
    }

    const int32_t sid = (int32_t)g_pc.io.read_word(TK_SLUS_SAVE_SCREEN_ID_VA);
    const int32_t boot_timer = (int32_t)g_pc.io.read_word(TK_SLUS_SAVE_BOOT_TIMER_VA);
    const int32_t unlock_mov = (int32_t)g_pc.io.read_word(TK_SLUS_SAVE_UNLOCK_MOV_VA);
    const int32_t ret_from_game = (int32_t)g_pc.io.read_word(TK_SLUS_SAVE_RET_GAME_VA);

    bool do_boot_autoload = false;
    bool do_post_match_autosave = false;
    bool do_open_save_load_panel = false;
    bool do_options_autosave = false;

    /* Apply any slot loaded while mid-match as soon as SLUS_007.52 is live again.
     * Skip post-match autosave on this VBlank so the freshly loaded slot is not overwritten. */
    const bool had_pending_load = g_pc.pending_apply_to_slus;
    if (had_pending_load && g_pc.has_live_block && boot_timer <= 58 &&
        tk_pc_save_unpack_to_guest(g_pc.live_block)) {
        g_pc.boot_autoloaded = true;
    }

    /* Back from an online match the game goes on where it stood, without the boot that loads the slot:
     * what was saved before the match is the baseline again, or nothing would be saved by itself any more. */
    if (!g_pc.has_last_saved_crc && g_pc.has_left_crc && !had_pending_load && boot_timer < 0 &&
        sid == TK_SLUS_SID_MAIN_MENU && g_pc.io.read_word(TK_SLUS_SAVE_MENU_READY_VA) == 1u) {
        g_pc.last_saved_payload_crc = g_pc.left_crc;
        g_pc.has_last_saved_crc = true;
    }
    /* The same after a state loaded in a fight: nothing is written now, but what the player changes from here on is. */
    if (g_pc.has_last_saved_crc) g_pc.owes_baseline = false;
    if (g_pc.owes_baseline && !had_pending_load && boot_timer < 0 &&
        sid == TK_SLUS_SID_MAIN_MENU && g_pc.io.read_word(TK_SLUS_SAVE_MENU_READY_VA) == 1u) {
        uint8_t block[TK_PC_SAVE_BLOCK_SIZE];
        if (tk_pc_save_pack_from_guest(block)) {
            g_pc.last_saved_payload_crc = tk_pc_save_crc32(block, TK_PC_SAVE_GUEST_PAYLOAD_SIZE);
            g_pc.has_last_saved_crc = true;
            g_pc.owes_baseline = false;
        }
    }

    /* 1. Seamless Boot Auto-Load & Post-Match Auto-Save Bypass */
    if (boot_timer >= 0 && boot_timer <= 58 && unlock_mov < 0) {
        if (ret_from_game == 0) {
            do_boot_autoload = !had_pending_load;
            if (g_pc.io.write_word) {
                g_pc.io.write_word(TK_SLUS_SAVE_BOOT_TIMER_VA, 0xFFFFFFFFu);
                g_pc.io.write_word(TK_SLUS_SAVE_MENU_READY_VA, 1u);
            }
            g_pc.sid19_bypasses++;
        } else {
            if (g_pc.auto_save && !had_pending_load) {
                do_post_match_autosave = true;
            }
            if (g_pc.io.write_word) {
                g_pc.io.write_word(TK_SLUS_SAVE_BOOT_TIMER_VA, 0xFFFFFFFFu);
                g_pc.io.write_word(TK_SLUS_SAVE_MENU_READY_VA, 1u);
            }
            g_pc.sid18_bypasses++;
        }
    }

    /* 2. Belt-and-suspenders: edge-latched SID 19 / SID 18 bypass (e.g. savestate load) */
    if (sid == TK_SLUS_SID_BOOT_LOAD) {
        if (!g_pc.sid19_latched) {
            g_pc.sid19_latched = true;
            do_boot_autoload = !had_pending_load;
            if (g_pc.io.write_word) {
                g_pc.io.write_word(TK_SLUS_SAVE_MENU_READY_VA, 1u);
                g_pc.io.write_word(TK_SLUS_SAVE_BACK_FLAG_VA, 1u);
                g_pc.io.write_word(TK_SLUS_SAVE_NEXT_SID_VA, 0u);
            }
            g_pc.sid19_bypasses++;
        }
    } else {
        g_pc.sid19_latched = false;
    }

    if (sid == TK_SLUS_SID_AUTOSAVE) {
        if (!g_pc.sid18_latched) {
            g_pc.sid18_latched = true;
            if (g_pc.auto_save && !had_pending_load) {
                do_post_match_autosave = true;
            }
            if (g_pc.io.write_word) {
                g_pc.io.write_word(TK_SLUS_SAVE_MENU_READY_VA, 1u);
                g_pc.io.write_word(TK_SLUS_SAVE_BACK_FLAG_VA, 1u);
                g_pc.io.write_word(TK_SLUS_SAVE_NEXT_SID_VA, 0u);
            }
            g_pc.sid18_bypasses++;
        }
    } else {
        g_pc.sid18_latched = false;
    }

    /* 3. OPTIONS -> SAVE / LOAD (SID 29) */
    if (sid == TK_SLUS_SID_OPTIONS_SAVE_LOAD) {
        if (!g_pc.sid29_latched) {
            g_pc.sid29_latched = true;
            g_pc.sid29_intercepts++;
            if (g_pc.io.write_word) {
                g_pc.io.write_word(TK_SLUS_SAVE_BACK_FLAG_VA, 1u);
                g_pc.io.write_word(TK_SLUS_SAVE_NEXT_SID_VA, 0u);
            }
            do_open_save_load_panel = true;
        }
    } else {
        g_pc.sid29_latched = false;
    }

    /* 4. Auto-save on Options exit (SID 9 -> SID 0) if guest options/controls changed, and once a
     * new record is signed: the 1998 code goes to RECORDS then instead of its own auto-save page */
    if (g_pc.prev_sid_valid &&
        (g_pc.prev_sid == TK_SLUS_SID_OPTIONS || g_pc.prev_sid == TK_SLUS_SID_RECORDS) &&
        sid == TK_SLUS_SID_MAIN_MENU) {
        do_options_autosave = true;
    }
    g_pc.prev_sid = sid;
    g_pc.prev_sid_valid = true;

    /* 5. A match begins: keep what the menus know, for Save Game and Quit during it */
    const bool launch = g_pc.io.read_word(TK_SLUS_SAVE_LAUNCH_VA) != 0u;
    if (launch && !g_pc.launch_latched && !had_pending_load && g_pc.has_last_saved_crc && boot_timer < 0) {
        uint8_t block[TK_PC_SAVE_BLOCK_SIZE];
        (void)tk_pc_save_pack_from_guest(block);
    }
    g_pc.launch_latched = launch;
    pc_unlock();

    /* Execute disk/UI actions outside g_pc lock so UI callbacks never deadlock with g_pc. */
    if (do_boot_autoload) {
        pc_perform_boot_autoload();
    }
    if (do_post_match_autosave) {
        (void)tk_pc_save_save_active(true);
    }
    if (do_open_save_load_panel) {
        pc_emit_open_panel();
    }
    if (do_options_autosave) {
        (void)pc_save(0, PC_IF_DIRTY);
    }
}

TkPcSaveResult tk_pc_save_on_clean_shutdown(void) {
    pc_lock();
    const bool ok = g_pc.initialized && g_pc.enabled && !pc_env_forces_disabled() && g_pc.auto_save;
    pc_unlock();
    return ok ? pc_save(0, PC_IF_DIRTY) : TK_PC_SAVE_OK;
}

/* =========================================================================
 * Diagnostics & TCP Debug Command ("tk_save_status")
 * ========================================================================= */

void tk_pc_save_get_status(TkPcSaveStatus *out) {
    if (!out) {
        return;
    }
    pc_lock();
    pc_ensure_init_locked();
    tk_pc_save_refresh_all_slots();
    memset(out, 0, sizeof(*out));
    out->initialized = g_pc.initialized;
    out->native_pc_saves = g_pc.enabled && !pc_env_forces_disabled();
    out->env_forced_off = pc_env_forces_disabled();
    out->auto_save = g_pc.auto_save;
    out->active_slot = (g_pc.active_slot >= 1 && g_pc.active_slot <= TK_PC_SAVE_SLOT_COUNT)
        ? g_pc.active_slot : 1;
    out->boot_autoloaded = g_pc.boot_autoloaded;
    out->migrated_from_mcd = g_pc.migrated_from_mcd;
    out->manual_save_count = g_pc.manual_save_count;
    out->manual_load_count = g_pc.manual_load_count;
    out->autosave_count = g_pc.autosave_count;
    out->backup_recovery_count = g_pc.backup_recovery_count;
    out->sid19_bypasses = g_pc.sid19_bypasses;
    out->sid18_bypasses = g_pc.sid18_bypasses;
    out->sid29_intercepts = g_pc.sid29_intercepts;
    for (int i = 0; i < TK_PC_SAVE_SLOT_COUNT; ++i) {
        out->slots[i] = g_pc.slots[i];
    }
    pc_unlock();
}

static void pc_json_escape(const char *src, char *dst, size_t dst_cap) {
    size_t w = 0u;
    if (!dst || dst_cap == 0u) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    for (size_t i = 0u; src[i] != '\0' && w + 2u < dst_cap; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            if (w + 3u >= dst_cap) break;
            dst[w++] = '\\';
            dst[w++] = (char)c;
        } else if (c >= 0x20u) {
            dst[w++] = (char)c;
        }
    }
    dst[w] = '\0';
}

bool tk_pc_save_format_status_json(char *buf, size_t buf_cap, size_t *out_len) {
    TkPcSaveStatus st;
    tk_pc_save_get_status(&st);

    char slots_json[3072];
    size_t slen = 0u;
    bool slots_overflow = false;
    slots_json[0] = '\0';
    for (int i = 0; i < TK_PC_SAVE_SLOT_COUNT; ++i) {
        const TkPcSaveSlotInfo *si = &st.slots[i];
        char esc_label[128], esc_sum[128], esc_ts[64], esc_gf[64];
        pc_json_escape(si->label, esc_label, sizeof(esc_label));
        pc_json_escape(si->summary, esc_sum, sizeof(esc_sum));
        pc_json_escape(si->timestamp_str, esc_ts, sizeof(esc_ts));
        pc_json_escape(si->guest_filename, esc_gf, sizeof(esc_gf));

        const size_t avail = (slen < sizeof(slots_json)) ? (sizeof(slots_json) - slen) : 0u;
        int k = snprintf(slots_json + slen,
                         avail,
                         "%s{\"slot\":%d,\"occupied\":%s,\"corrupt\":%s,"
                         "\"recovered_from_backup\":%s,\"migrated_from_mcd\":%s,"
                         "\"has_unlocked_data\":%s,\"timestamp_utc\":%lld,"
                         "\"timestamp\":\"%s\",\"label\":\"%s\",\"summary\":\"%s\","
                         "\"guest_filename\":\"%s\",\"crc32\":\"0x%08X\"}",
                         (i > 0) ? "," : "",
                         (int)si->slot,
                         si->occupied ? "true" : "false",
                         si->corrupt ? "true" : "false",
                         si->recovered_from_backup ? "true" : "false",
                         si->migrated_from_mcd ? "true" : "false",
                         si->has_unlocked_data ? "true" : "false",
                         (long long)si->timestamp_utc,
                         esc_ts,
                         esc_label,
                         esc_sum,
                         esc_gf,
                         si->payload_crc32);
        if (k < 0 || (size_t)k >= avail) {
            slots_overflow = true;
            break;
        }
        slen += (size_t)k;
    }
    if (slots_overflow) {
        return false;
    }

    char *dst = (buf && buf_cap > 0u) ? buf : NULL;
    size_t cap = (buf && buf_cap > 0u) ? buf_cap : 0u;
    int n = snprintf(dst, cap,
                     "{\"native_pc_saves\":%s,\"env_forced_off\":%s,\"auto_save\":%s,"
                     "\"active_slot\":%d,\"boot_autoloaded\":%s,\"migrated_from_mcd\":%s,"
                     "\"autosave_count\":%llu,\"manual_save_count\":%llu,"
                     "\"manual_load_count\":%llu,\"backup_recovery_count\":%llu,"
                     "\"sid19_bypasses\":%llu,\"sid18_bypasses\":%llu,"
                     "\"sid29_intercepts\":%llu,\"slots\":[%s]}",
                     st.native_pc_saves ? "true" : "false",
                     st.env_forced_off ? "true" : "false",
                     st.auto_save ? "true" : "false",
                     (int)st.active_slot,
                     st.boot_autoloaded ? "true" : "false",
                     st.migrated_from_mcd ? "true" : "false",
                     (unsigned long long)st.autosave_count,
                     (unsigned long long)st.manual_save_count,
                     (unsigned long long)st.manual_load_count,
                     (unsigned long long)st.backup_recovery_count,
                     (unsigned long long)st.sid19_bypasses,
                     (unsigned long long)st.sid18_bypasses,
                     (unsigned long long)st.sid29_intercepts,
                     slots_json);
    if (n < 0) {
        return false;
    }
    if (out_len) {
        *out_len = (size_t)n;
    }
    return buf && buf_cap > (size_t)n;
}

const char *tk_pc_save_result_str(TkPcSaveResult res) {
    switch (res) {
    case TK_PC_SAVE_OK:                  return "OK";
    case TK_PC_SAVE_ERR_DISABLED:        return "Native PC saves disabled";
    case TK_PC_SAVE_ERR_INVALID_ARG:     return "Invalid argument";
    case TK_PC_SAVE_ERR_SLOT_RANGE:      return "Slot out of range (1-3)";
    case TK_PC_SAVE_ERR_EMPTY:           return "Save slot is empty";
    case TK_PC_SAVE_ERR_CORRUPT:         return "Save file is corrupt";
    case TK_PC_SAVE_ERR_IO:              return "Disk I/O error";
    case TK_PC_SAVE_ERR_GUEST_NOT_READY: return "Game state not ready";
    default:                             return "Unknown error";
    }
}
