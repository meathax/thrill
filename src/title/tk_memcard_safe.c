#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "tk_memcard_safe.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* =========================================================================
 * PS1 Memory Card Pure Format & Checksum Inspection
 * ========================================================================= */

static uint16_t tk_read_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t tk_read_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

uint8_t tk_memcard_frame_xor(const uint8_t frame[TK_MC_FRAME_SIZE]) {
    uint8_t x = 0u;
    if (!frame) {
        return 0u;
    }
    for (uint32_t i = 0u; i < TK_MC_FRAME_SIZE - 1u; ++i) {
        x ^= frame[i];
    }
    return x;
}

static bool tk_is_uniform_byte(const uint8_t *buf, size_t len, uint8_t value) {
    for (size_t i = 0u; i < len; ++i) {
        if (buf[i] != value) {
            return false;
        }
    }
    return true;
}

static bool tk_mc_state_is_known_good(TkMcState st) {
    return st == TK_MC_VALID || st == TK_MC_BLANK || st == TK_MC_FULL;
}

TkMcState tk_memcard_classify_image(const uint8_t *data,
                                    size_t size,
                                    TkMcInspection *out_info) {
    TkMcInspection info;
    memset(&info, 0, sizeof(info));
    info.file_size = (uint64_t)size;

    if (!data || size != TK_MC_IMAGE_SIZE) {
        info.state = TK_MC_CORRUPT;
        info.image_state = TK_MC_CORRUPT;
        if (out_info) {
            *out_info = info;
        }
        return TK_MC_CORRUPT;
    }

    /* Check for factory unformatted card (entire 128 KiB all 0x00 or all 0xFF,
     * with no "MC" header). A zeroed block 0 with non-zero save blocks is CORRUPT. */
    const bool img_all_00 = tk_is_uniform_byte(data, TK_MC_IMAGE_SIZE, 0x00u);
    const bool img_all_ff = tk_is_uniform_byte(data, TK_MC_IMAGE_SIZE, 0xFFu);
    if (img_all_00 || img_all_ff) {
        info.state = TK_MC_UNFORMATTED;
        info.image_state = TK_MC_UNFORMATTED;
        if (out_info) {
            *out_info = info;
        }
        return TK_MC_UNFORMATTED;
    }

    info.header_magic_ok = (data[0] == 'M' && data[1] == 'C');
    info.header_checksum_ok = (tk_memcard_frame_xor(&data[0]) == data[0x7Fu]);

    uint32_t used = 0u;
    uint32_t free_cnt = 0u;
    uint32_t bad_mask = 0u;
    uint32_t alloc_arr[TK_MC_DATA_BLOCKS];
    uint16_t next_arr[TK_MC_DATA_BLOCKS];
    memset(alloc_arr, 0, sizeof(alloc_arr));
    memset(next_arr, 0xFF, sizeof(next_arr));

    for (uint32_t s = 1u; s <= TK_MC_DATA_BLOCKS; ++s) {
        const uint8_t *frame = data + (size_t)s * TK_MC_FRAME_SIZE;
        const uint8_t expected_xor = tk_memcard_frame_xor(frame);
        const uint32_t alloc = tk_read_le32(frame);
        const uint16_t next_block = tk_read_le16(frame + 8u);
        alloc_arr[s - 1u] = alloc;
        next_arr[s - 1u] = next_block;
        bool frame_ok = (expected_xor == frame[0x7Fu]);

        if (frame_ok) {
            switch (alloc) {
                case 0x00000051u: /* In use: first-or-only block */
                    if (next_block != 0xFFFFu &&
                        (next_block >= TK_MC_DATA_BLOCKS || next_block == (uint16_t)(s - 1u))) {
                        frame_ok = false;
                    } else {
                        used++;
                    }
                    break;
                case 0x00000052u: /* In use: middle block */
                    if (next_block >= TK_MC_DATA_BLOCKS || next_block == (uint16_t)(s - 1u)) {
                        frame_ok = false;
                    } else {
                        used++;
                    }
                    break;
                case 0x00000053u: /* In use: last block */
                    if (next_block != 0xFFFFu) {
                        frame_ok = false;
                    } else {
                        used++;
                    }
                    break;
                case 0x000000A0u: /* Free: freshly formatted */
                case 0x000000A1u: /* Free: deleted first */
                case 0x000000A2u: /* Free: deleted middle */
                case 0x000000A3u: /* Free: deleted last */
                    free_cnt++;
                    break;
                default:
                    frame_ok = false;
                    break;
            }
        }

        if (!frame_ok) {
            bad_mask |= (1u << (s - 1u));
        }
    }

    /* Validate multi-block link integrity: acyclicity, valid continuation targets,
     * and zero orphan 0x52/0x53 blocks. */
    if (bad_mask == 0u) {
        uint8_t visited_in_chain[TK_MC_DATA_BLOCKS];
        memset(visited_in_chain, 0, sizeof(visited_in_chain));
        for (uint32_t i = 0u; i < TK_MC_DATA_BLOCKS; ++i) {
            if (alloc_arr[i] != 0x00000051u) {
                continue;
            }
            visited_in_chain[i] = 1u;
            uint16_t cur = next_arr[i];
            uint32_t steps = 0u;
            while (cur != 0xFFFFu) {
                if (cur >= TK_MC_DATA_BLOCKS || visited_in_chain[cur] || steps >= TK_MC_DATA_BLOCKS) {
                    bad_mask |= (1u << i);
                    break;
                }
                const uint32_t na = alloc_arr[cur];
                if (na != 0x00000052u && na != 0x00000053u) {
                    bad_mask |= (1u << i) | (1u << cur);
                    break;
                }
                visited_in_chain[cur] = 1u;
                if (na == 0x00000053u) {
                    break;
                }
                cur = next_arr[cur];
                steps++;
            }
        }
        for (uint32_t i = 0u; i < TK_MC_DATA_BLOCKS; ++i) {
            if ((alloc_arr[i] == 0x00000052u || alloc_arr[i] == 0x00000053u) &&
                !visited_in_chain[i]) {
                bad_mask |= (1u << i);
            }
        }
    }

    info.dir_checksums_ok = (bad_mask == 0u);
    info.bad_dir_mask = bad_mask;
    info.used_blocks = used;
    info.free_blocks = free_cnt;

    TkMcState result;
    if (!info.header_magic_ok || !info.header_checksum_ok || !info.dir_checksums_ok) {
        result = TK_MC_CORRUPT;
    } else if (used == 0u) {
        result = TK_MC_BLANK;
    } else if (used == TK_MC_DATA_BLOCKS) {
        result = TK_MC_FULL;
    } else {
        result = TK_MC_VALID;
    }

    info.state = result;
    info.image_state = result;
    if (out_info) {
        *out_info = info;
    }
    return result;
}

void tk_memcard_format_image(uint8_t out_image[TK_MC_IMAGE_SIZE]) {
    if (!out_image) {
        return;
    }

    memset(out_image, 0xFF, TK_MC_IMAGE_SIZE);

    /* Frame 0: Header ("MC" magic + XOR checksum at 0x7F). */
    memset(&out_image[0], 0x00, TK_MC_FRAME_SIZE);
    out_image[0] = 'M';
    out_image[1] = 'C';
    out_image[0x7Fu] = tk_memcard_frame_xor(&out_image[0]);

    /* Frames 1..15: Directory entries (free = 0xA0, next = 0xFFFF). */
    for (uint32_t s = 1u; s <= TK_MC_DATA_BLOCKS; ++s) {
        uint8_t *f = &out_image[s * TK_MC_FRAME_SIZE];
        memset(f, 0x00, TK_MC_FRAME_SIZE);
        f[0] = 0xA0u;
        f[8] = 0xFFu;
        f[9] = 0xFFu;
        f[0x7Fu] = tk_memcard_frame_xor(f);
    }

    /* Frames 16..35: Broken sector list (0xFFFFFFFF = none). */
    for (uint32_t s = 16u; s <= 35u; ++s) {
        uint8_t *f = &out_image[s * TK_MC_FRAME_SIZE];
        memset(f, 0x00, TK_MC_FRAME_SIZE);
        f[0] = 0xFFu;
        f[1] = 0xFFu;
        f[2] = 0xFFu;
        f[3] = 0xFFu;
        f[8] = 0xFFu;
        f[9] = 0xFFu;
        f[0x7Fu] = tk_memcard_frame_xor(f);
    }

    /* Frames 36..62: Unused / broken sector replacement slots. */
    for (uint32_t s = 36u; s <= 62u; ++s) {
        memset(&out_image[s * TK_MC_FRAME_SIZE], 0x00, TK_MC_FRAME_SIZE);
    }

    /* Frame 63: Write test frame (copy of header frame 0). */
    memcpy(&out_image[63u * TK_MC_FRAME_SIZE], &out_image[0], TK_MC_FRAME_SIZE);
}

/* =========================================================================
 * Platform UTF-8 File & Directory Primitives (Windows / POSIX)
 * ========================================================================= */

#ifdef _WIN32

static wchar_t *tk_utf8_to_wide(const char *utf8) {
    if (!utf8) {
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

static bool tk_file_exists_utf8(const char *path) {
    wchar_t *w = tk_utf8_to_wide(path);
    if (!w) {
        return false;
    }
    DWORD attrs = GetFileAttributesW(w);
    free(w);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0u;
}

static bool tk_file_is_readonly_utf8(const char *path) {
    wchar_t *w = tk_utf8_to_wide(path);
    if (!w) {
        return false;
    }
    DWORD attrs = GetFileAttributesW(w);
    free(w);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    if ((attrs & FILE_ATTRIBUTE_READONLY) != 0u) {
        return true;
    }
    /* Probe write access without modifying contents/timestamps (ACL read-only). */
    wchar_t *w2 = tk_utf8_to_wide(path);
    if (!w2) {
        return true;
    }
    HANDLE h = CreateFileW(w2, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w2);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        return err == ERROR_ACCESS_DENIED || err == ERROR_WRITE_PROTECT;
    }
    CloseHandle(h);
    return false;
}

static TkMcResult tk_ensure_dir_recursive_utf8(const char *dir) {
    if (!dir || !dir[0]) {
        return TK_MC_ERR_INVALID_PATH;
    }
    char buf[TK_MC_PATH_MAX];
    size_t len = strlen(dir);
    if (len >= sizeof(buf)) {
        return TK_MC_ERR_INVALID_PATH;
    }
    memcpy(buf, dir, len + 1u);

    for (size_t i = 0u; i < len; ++i) {
        if (buf[i] == '/') {
            buf[i] = '\\';
        }
    }
    while (len > 1u && buf[len - 1u] == '\\') {
        if (len == 3u && buf[1] == ':') {
            break;
        }
        buf[--len] = '\0';
    }

    size_t start_idx = 1u;
    if (len >= 4u && buf[0] == '\\' && buf[1] == '\\') {
        if (buf[2] == '?' && buf[3] == '\\') {
            start_idx = (len >= 6u && buf[5] == ':') ? 7u : 4u;
        } else {
            size_t slashes = 0u;
            start_idx = 2u;
            while (start_idx < len && slashes < 2u) {
                if (buf[start_idx] == '\\') {
                    slashes++;
                }
                start_idx++;
            }
        }
    }

    for (size_t i = start_idx; i <= len; ++i) {
        if (buf[i] == '\\' || buf[i] == '\0') {
            if (i == 2u && buf[1] == ':') {
                continue;
            }
            char saved = buf[i];
            buf[i] = '\0';
            wchar_t *w = tk_utf8_to_wide(buf);
            if (!w) {
                return TK_MC_ERR_INVALID_PATH;
            }
            DWORD attrs = GetFileAttributesW(w);
            if (attrs == INVALID_FILE_ATTRIBUTES) {
                if (!CreateDirectoryW(w, NULL)) {
                    DWORD err = GetLastError();
                    if (err != ERROR_ALREADY_EXISTS) {
                        free(w);
                        return (err == ERROR_ACCESS_DENIED || err == ERROR_WRITE_PROTECT)
                            ? TK_MC_ERR_READ_ONLY
                            : TK_MC_ERR_IO;
                    }
                }
            } else if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
                free(w);
                return TK_MC_ERR_IO;
            }
            free(w);
            buf[i] = saved;
        }
    }
    return TK_MC_OK;
}

static TkMcResult tk_read_file_bounded_utf8(const char *path,
                                            uint8_t *buf,
                                            size_t cap,
                                            size_t *out_read,
                                            uint64_t *out_file_size) {
    wchar_t *w = tk_utf8_to_wide(path);
    if (!w) {
        return TK_MC_ERR_INVALID_PATH;
    }
    HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return TK_MC_ERR_MISSING;
        }
        return TK_MC_ERR_IO;
    }

    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(h, &fsz) || fsz.QuadPart < 0) {
        CloseHandle(h);
        return TK_MC_ERR_IO;
    }
    if (out_file_size) {
        *out_file_size = (uint64_t)fsz.QuadPart;
    }

    size_t to_read = cap;
    if ((uint64_t)fsz.QuadPart < (uint64_t)to_read) {
        to_read = (size_t)fsz.QuadPart;
    }

    size_t total = 0u;
    while (total < to_read) {
        DWORD chunk = (DWORD)((to_read - total) > 65536u ? 65536u : (to_read - total));
        DWORD got = 0u;
        if (!ReadFile(h, buf + total, chunk, &got, NULL)) {
            CloseHandle(h);
            return TK_MC_ERR_IO;
        }
        if (got == 0u) {
            break;
        }
        total += (size_t)got;
    }

    CloseHandle(h);
    if (out_read) {
        *out_read = total;
    }
    return TK_MC_OK;
}

/* Write complete buffer to `tmp_path` and call FlushFileBuffers before close. */
static TkMcResult tk_write_and_flush_file_utf8(const char *tmp_path,
                                               const uint8_t *data,
                                               size_t size) {
    wchar_t *w = tk_utf8_to_wide(tmp_path);
    if (!w) {
        return TK_MC_ERR_INVALID_PATH;
    }

    HANDLE h = CreateFileW(w, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        free(w);
        return (err == ERROR_ACCESS_DENIED || err == ERROR_WRITE_PROTECT)
            ? TK_MC_ERR_READ_ONLY
            : TK_MC_ERR_IO;
    }

    size_t written_total = 0u;
    while (written_total < size) {
        DWORD chunk = (DWORD)((size - written_total) > 65536u ? 65536u : (size - written_total));
        DWORD wrote = 0u;
        if (!WriteFile(h, data + written_total, chunk, &wrote, NULL) || wrote == 0u) {
            CloseHandle(h);
            (void)DeleteFileW(w);
            free(w);
            return TK_MC_ERR_IO;
        }
        written_total += (size_t)wrote;
    }

    if (!FlushFileBuffers(h)) {
        CloseHandle(h);
        (void)DeleteFileW(w);
        free(w);
        return TK_MC_ERR_IO;
    }

    if (!CloseHandle(h)) {
        (void)DeleteFileW(w);
        free(w);
        return TK_MC_ERR_IO;
    }

    free(w);
    return TK_MC_OK;
}

static TkMcResult tk_atomic_replace_utf8(const char *src_path, const char *dst_path) {
    wchar_t *ws = tk_utf8_to_wide(src_path);
    wchar_t *wd = tk_utf8_to_wide(dst_path);
    if (!ws || !wd) {
        free(ws);
        free(wd);
        return TK_MC_ERR_INVALID_PATH;
    }

    BOOL ok = FALSE;
    DWORD err = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 10; ++attempt) {
        ok = MoveFileExW(ws, wd, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (ok) {
            err = ERROR_SUCCESS;
            break;
        }
        err = GetLastError();
        if (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED) {
            break;
        }
        Sleep(20u);
    }
    free(ws);
    free(wd);

    if (!ok) {
        return (err == ERROR_ACCESS_DENIED || err == ERROR_WRITE_PROTECT)
            ? TK_MC_ERR_READ_ONLY
            : TK_MC_ERR_IO;
    }
    return TK_MC_OK;
}

static void tk_delete_file_utf8(const char *path) {
    wchar_t *w = tk_utf8_to_wide(path);
    if (w) {
        (void)DeleteFileW(w);
        free(w);
    }
}

#else /* POSIX */

static bool tk_file_exists_utf8(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool tk_file_is_readonly_utf8(const char *path) {
    if (!tk_file_exists_utf8(path)) {
        return false;
    }
    return access(path, W_OK) != 0;
}

static TkMcResult tk_ensure_dir_recursive_utf8(const char *dir) {
    if (!dir || !dir[0]) {
        return TK_MC_ERR_INVALID_PATH;
    }
    char buf[TK_MC_PATH_MAX];
    size_t len = strlen(dir);
    if (len >= sizeof(buf)) {
        return TK_MC_ERR_INVALID_PATH;
    }
    memcpy(buf, dir, len + 1u);
    while (len > 1u && buf[len - 1u] == '/') {
        buf[--len] = '\0';
    }
    size_t start_idx = 1u;
    if (len >= 4u && buf[0] == '\\' && buf[1] == '\\') {
        if (buf[2] == '?' && buf[3] == '\\') {
            start_idx = (len >= 6u && buf[5] == ':') ? 7u : 4u;
        } else {
            size_t slashes = 0u;
            start_idx = 2u;
            while (start_idx < len && slashes < 2u) {
                if (buf[start_idx] == '\\') {
                    slashes++;
                }
                start_idx++;
            }
        }
    }

    for (size_t i = start_idx; i <= len; ++i) {
        if (buf[i] == '/' || buf[i] == '\0') {
            char saved = buf[i];
            buf[i] = '\0';
            if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
                return (errno == EACCES || errno == EROFS) ? TK_MC_ERR_READ_ONLY : TK_MC_ERR_IO;
            }
            buf[i] = saved;
        }
    }
    return TK_MC_OK;
}

static TkMcResult tk_read_file_bounded_utf8(const char *path,
                                            uint8_t *buf,
                                            size_t cap,
                                            size_t *out_read,
                                            uint64_t *out_file_size) {
    struct stat st;
    if (stat(path, &st) != 0) {
        return (errno == ENOENT) ? TK_MC_ERR_MISSING : TK_MC_ERR_IO;
    }
    if (out_file_size) {
        *out_file_size = (uint64_t)st.st_size;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return (errno == ENOENT) ? TK_MC_ERR_MISSING : TK_MC_ERR_IO;
    }
    size_t to_read = cap;
    if ((uint64_t)st.st_size < (uint64_t)to_read) {
        to_read = (size_t)st.st_size;
    }
    size_t total = 0u;
    while (total < to_read) {
        ssize_t got = read(fd, buf + total, to_read - total);
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            return TK_MC_ERR_IO;
        }
        if (got == 0) {
            break;
        }
        total += (size_t)got;
    }
    close(fd);
    if (out_read) {
        *out_read = total;
    }
    return TK_MC_OK;
}

static TkMcResult tk_write_and_flush_file_utf8(const char *tmp_path,
                                               const uint8_t *data,
                                               size_t size) {
    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return (errno == EACCES || errno == EROFS) ? TK_MC_ERR_READ_ONLY : TK_MC_ERR_IO;
    }
    size_t written = 0u;
    while (written < size) {
        ssize_t n = write(fd, data + written, size - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            unlink(tmp_path);
            return TK_MC_ERR_IO;
        }
        written += (size_t)n;
    }
    if (fsync(fd) != 0) {
        close(fd);
        unlink(tmp_path);
        return TK_MC_ERR_IO;
    }
    if (close(fd) != 0) {
        unlink(tmp_path);
        return TK_MC_ERR_IO;
    }
    return TK_MC_OK;
}

static TkMcResult tk_atomic_replace_utf8(const char *src_path, const char *dst_path) {
    if (rename(src_path, dst_path) != 0) {
        return (errno == EACCES || errno == EROFS) ? TK_MC_ERR_READ_ONLY : TK_MC_ERR_IO;
    }
    const char *slash = strrchr(dst_path, '/');
    if (slash && slash > dst_path) {
        char dir_buf[TK_MC_PATH_MAX];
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
    return TK_MC_OK;
}

static void tk_delete_file_utf8(const char *path) {
    (void)unlink(path);
}

#endif

/* =========================================================================
 * Path Validation & Isolation
 * ========================================================================= */

static bool tk_is_win_reserved_name(const char *s, size_t len) {
    /* Compare base stem before optional '.' against CON/PRN/AUX/NUL/COM1..9/LPT1..9. */
    size_t stem = 0u;
    while (stem < len && s[stem] != '.') {
        stem++;
    }
    if (stem < 3u || stem > 4u) {
        return false;
    }
    char up[5];
    for (size_t i = 0u; i < stem; ++i) {
        up[i] = (char)toupper((unsigned char)s[i]);
    }
    up[stem] = '\0';
    if (stem == 3u) {
        return strcmp(up, "CON") == 0 || strcmp(up, "PRN") == 0 ||
               strcmp(up, "AUX") == 0 || strcmp(up, "NUL") == 0;
    }
    if ((strncmp(up, "COM", 3u) == 0 || strncmp(up, "LPT", 3u) == 0) &&
        up[3] >= '1' && up[3] <= '9') {
        return true;
    }
    return false;
}

static bool tk_is_safe_path_component(const char *s) {
    if (!s || !s[0]) {
        return false;
    }
    if (strcmp(s, ".") == 0 || strcmp(s, "..") == 0) {
        return false;
    }
    size_t len = strlen(s);
    if (len >= 120u) {
        return false;
    }
    /* Reject trailing dots/spaces (Windows path quirk) and reserved device names. */
    if (s[len - 1u] == '.' || s[len - 1u] == ' ' || tk_is_win_reserved_name(s, len)) {
        return false;
    }
    for (size_t i = 0u; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return false;
        }
        if (c == '.' && i + 1u < len && s[i + 1u] == '.') {
            return false;
        }
    }
    return true;
}

static void tk_normalize_path_for_compare(const char *in, char *out, size_t cap) {
    if (!in || !out || cap == 0u) {
        return;
    }
    char tmp[TK_MC_PATH_MAX];
    size_t t = 0u;
    for (size_t i = 0u; in[i] != '\0' && t + 1u < sizeof(tmp); ++i) {
        char c = in[i];
        if (c == '\\') {
            c = '/';
        }
#ifdef _WIN32
        c = (char)tolower((unsigned char)c);
#endif
        if (c == '/' && t > 0u && tmp[t - 1u] == '/') {
            continue;
        }
        tmp[t++] = c;
    }
    tmp[t] = '\0';

    /* Lexically collapse '.' and '..' segments so isolation checks cannot be bypassed. */
    const char *segs[128];
    size_t seg_lens[128];
    size_t seg_count = 0u;
    size_t prefix_len = 0u;
    if (t >= 2u && tmp[1] == ':') {
        prefix_len = (t >= 3u && tmp[2] == '/') ? 3u : 2u;
    } else if (t >= 1u && tmp[0] == '/') {
        prefix_len = 1u;
    }

    size_t p = prefix_len;
    while (p < t) {
        while (p < t && tmp[p] == '/') {
            p++;
        }
        if (p >= t) {
            break;
        }
        size_t s0 = p;
        while (p < t && tmp[p] != '/') {
            p++;
        }
        size_t sl = p - s0;
        if (sl == 1u && tmp[s0] == '.') {
            continue;
        }
        if (sl == 2u && tmp[s0] == '.' && tmp[s0 + 1u] == '.') {
            if (seg_count > 0u &&
                !(seg_lens[seg_count - 1u] == 2u &&
                  segs[seg_count - 1u][0] == '.' && segs[seg_count - 1u][1] == '.')) {
                seg_count--;
            } else if (prefix_len == 0u && seg_count < 128u) {
                segs[seg_count] = tmp + s0;
                seg_lens[seg_count] = sl;
                seg_count++;
            }
            continue;
        }
        if (seg_count < 128u) {
            segs[seg_count] = tmp + s0;
            seg_lens[seg_count] = sl;
            seg_count++;
        }
    }

    size_t o = 0u;
    for (size_t i = 0u; i < prefix_len && o + 1u < cap; ++i) {
        out[o++] = tmp[i];
    }
    for (size_t i = 0u; i < seg_count; ++i) {
        if (o > 0u && out[o - 1u] != '/' && o + 1u < cap) {
            out[o++] = '/';
        }
        for (size_t j = 0u; j < seg_lens[i] && o + 1u < cap; ++j) {
            out[o++] = segs[i][j];
        }
    }
    while (o > 1u && out[o - 1u] == '/') {
        if (o == 3u && out[1] == ':') {
            break;
        }
        --o;
    }
    out[o] = '\0';
}

static bool tk_paths_overlap(const char *a_raw, const char *b_raw) {
    if (!a_raw || !a_raw[0] || !b_raw || !b_raw[0]) {
        return false;
    }
    char a[TK_MC_PATH_MAX];
    char b[TK_MC_PATH_MAX];
    tk_normalize_path_for_compare(a_raw, a, sizeof(a));
    tk_normalize_path_for_compare(b_raw, b, sizeof(b));

    const size_t la = strlen(a);
    const size_t lb = strlen(b);
    if (la == lb && strcmp(a, b) == 0) {
        return true;
    }
    if (la < lb && strncmp(a, b, la) == 0 && b[la] == '/') {
        return true;
    }
    if (lb < la && strncmp(b, a, lb) == 0 && a[lb] == '/') {
        return true;
    }
    return false;
}

static bool tk_has_forbidden_storage_segment(const char *dir) {
    char norm[TK_MC_PATH_MAX];
    tk_normalize_path_for_compare(dir, norm, sizeof(norm));
    const char *p = norm;
    while (*p) {
        while (*p == '/') {
            ++p;
        }
        if (!*p) {
            break;
        }
        const char *seg_start = p;
        while (*p && *p != '/') {
            ++p;
        }
        const size_t seg_len = (size_t)(p - seg_start);
        if ((seg_len == 5u && strncmp(seg_start, "cache", 5u) == 0) ||
            (seg_len == 6u && strncmp(seg_start, "builds", 6u) == 0) ||
            (seg_len == 7u && strncmp(seg_start, "staging", 7u) == 0) ||
            (seg_len == 10u && strncmp(seg_start, "savestates", 10u) == 0)) {
            return true;
        }
    }
    return false;
}

TkMcResult tk_memcard_build_paths(const char *base_profiles_dir,
                                  const char *profile_name,
                                  const char *revision_key,
                                  int slot_index,
                                  TkMcSlotPaths *out_paths) {
    if (!base_profiles_dir || !base_profiles_dir[0] || !out_paths) {
        return TK_MC_ERR_INVALID_ARG;
    }
    if (slot_index < 0 || slot_index >= TK_MC_SLOT_COUNT) {
        return TK_MC_ERR_SLOT_OUT_OF_RANGE;
    }
    if (!tk_is_safe_path_component(profile_name) ||
        !tk_is_safe_path_component(revision_key)) {
        return TK_MC_ERR_INVALID_PATH;
    }
    if (tk_has_forbidden_storage_segment(base_profiles_dir)) {
        return TK_MC_ERR_PATH_NOT_ISOLATED;
    }

    memset(out_paths, 0, sizeof(*out_paths));

    /* Strip trailing slashes from base_profiles_dir cleanly. */
    char base[TK_MC_PATH_MAX];
    size_t blen = strlen(base_profiles_dir);
    if (blen >= sizeof(base)) {
        return TK_MC_ERR_INVALID_PATH;
    }
    memcpy(base, base_profiles_dir, blen + 1u);
    while (blen > 1u && (base[blen - 1u] == '/' || base[blen - 1u] == '\\')) {
        if (blen == 3u && base[1] == ':') {
            break;
        }
        base[--blen] = '\0';
    }

    int n = snprintf(out_paths->card_dir, sizeof(out_paths->card_dir),
                     "%s/%s/cards/%s/slot%d",
                     base, profile_name, revision_key, slot_index);
    if (n <= 0 || (size_t)n >= sizeof(out_paths->card_dir)) {
        return TK_MC_ERR_INVALID_PATH;
    }

    n = snprintf(out_paths->card_path, sizeof(out_paths->card_path),
                 "%s/card.mcr", out_paths->card_dir);
    if (n <= 0 || (size_t)n >= sizeof(out_paths->card_path)) {
        return TK_MC_ERR_INVALID_PATH;
    }

    n = snprintf(out_paths->tmp_path, sizeof(out_paths->tmp_path),
                 "%s/card.mcr.tmp", out_paths->card_dir);
    if (n <= 0 || (size_t)n >= sizeof(out_paths->tmp_path)) {
        return TK_MC_ERR_INVALID_PATH;
    }

    for (int i = 0; i < TK_MC_MAX_BACKUPS; ++i) {
        n = snprintf(out_paths->backup_paths[i], sizeof(out_paths->backup_paths[i]),
                     "%s/card.mcr.bak%d", out_paths->card_dir, i + 1);
        if (n <= 0 || (size_t)n >= sizeof(out_paths->backup_paths[i])) {
            return TK_MC_ERR_INVALID_PATH;
        }
    }

    return TK_MC_OK;
}

TkMcResult tk_memcard_check_path_isolation(const char *card_dir,
                                           const char *disposable_cache_dir,
                                           const char *savestate_dir) {
    if (!card_dir || !card_dir[0]) {
        return TK_MC_ERR_INVALID_ARG;
    }
    if (tk_has_forbidden_storage_segment(card_dir)) {
        return TK_MC_ERR_PATH_NOT_ISOLATED;
    }
    if (disposable_cache_dir && disposable_cache_dir[0] &&
        tk_paths_overlap(card_dir, disposable_cache_dir)) {
        return TK_MC_ERR_PATH_NOT_ISOLATED;
    }
    if (savestate_dir && savestate_dir[0] &&
        tk_paths_overlap(card_dir, savestate_dir)) {
        return TK_MC_ERR_PATH_NOT_ISOLATED;
    }
    return TK_MC_OK;
}

/* =========================================================================
 * Inspection, Opening, Atomic Commit, Backup Rotation, Restore
 * ========================================================================= */

static TkMcState tk_inspect_single_file_bytes(const char *path,
                                              uint8_t *opt_out_image,
                                              TkMcInspection *out_info) {
    TkMcInspection info;
    memset(&info, 0, sizeof(info));

    uint8_t *buf = opt_out_image ? opt_out_image : (uint8_t *)malloc(TK_MC_IMAGE_SIZE);
    if (!buf) {
        info.state = TK_MC_CORRUPT;
        info.image_state = TK_MC_CORRUPT;
        if (out_info) {
            *out_info = info;
        }
        return TK_MC_CORRUPT;
    }

    size_t got = 0u;
    uint64_t fsz = 0u;
    TkMcResult rr = tk_read_file_bounded_utf8(path, buf, TK_MC_IMAGE_SIZE, &got, &fsz);
    if (rr == TK_MC_ERR_MISSING) {
        if (!opt_out_image) {
            free(buf);
        }
        info.file_exists = false;
        info.state = TK_MC_MISSING;
        info.image_state = TK_MC_MISSING;
        if (out_info) {
            *out_info = info;
        }
        return TK_MC_MISSING;
    }
    if (rr != TK_MC_OK) {
        if (!opt_out_image) {
            free(buf);
        }
        info.file_exists = true;
        info.state = TK_MC_CORRUPT;
        info.image_state = TK_MC_CORRUPT;
        if (out_info) {
            *out_info = info;
        }
        return TK_MC_CORRUPT;
    }

    TkMcState img_state;
    if (fsz != TK_MC_IMAGE_SIZE || got != TK_MC_IMAGE_SIZE) {
        img_state = TK_MC_CORRUPT;
        info.file_size = fsz;
        info.state = TK_MC_CORRUPT;
        info.image_state = TK_MC_CORRUPT;
    } else {
        img_state = tk_memcard_classify_image(buf, got, &info);
    }

    info.file_exists = true;
    info.file_size = fsz;
    info.is_read_only = tk_file_is_readonly_utf8(path);
    info.image_state = img_state;
    /* Preserve TK_MC_CORRUPT visibility even when the file is also read-only. */
    info.state = (img_state == TK_MC_CORRUPT) ? TK_MC_CORRUPT
               : (info.is_read_only ? TK_MC_READ_ONLY : img_state);

    if (!opt_out_image) {
        free(buf);
    }
    if (out_info) {
        *out_info = info;
    }
    return info.state;
}

static void tk_scan_backups(const TkMcSlotPaths *paths, TkMcInspection *info) {
    info->has_stale_tmp = tk_file_exists_utf8(paths->tmp_path);
    info->available_backups = 0;
    info->best_backup_index = 0;
    for (int i = 0; i < TK_MC_MAX_BACKUPS; ++i) {
        info->backup_valid[i] = false;
        if (tk_file_exists_utf8(paths->backup_paths[i])) {
            TkMcInspection binfo;
            (void)tk_inspect_single_file_bytes(paths->backup_paths[i], NULL, &binfo);
            if (tk_mc_state_is_known_good(binfo.image_state)) {
                info->backup_valid[i] = true;
                info->available_backups++;
                if (info->best_backup_index == 0) {
                    info->best_backup_index = i + 1; /* 1-based: .bak1 is newest */
                }
            }
        }
    }
}

TkMcResult tk_memcard_inspect_paths(const TkMcSlotPaths *paths,
                                    TkMcInspection *out_info) {
    if (!paths || !out_info) {
        return TK_MC_ERR_INVALID_ARG;
    }
    (void)tk_inspect_single_file_bytes(paths->card_path, NULL, out_info);
    tk_scan_backups(paths, out_info);
    return TK_MC_OK;
}

TkMcResult tk_memcard_open_slot(TkMemcardSlot *slot,
                                const char *base_profiles_dir,
                                const char *profile_name,
                                const char *revision_key,
                                int slot_index) {
    if (!slot) {
        return TK_MC_ERR_INVALID_ARG;
    }

    TkMcSlotPaths paths;
    TkMcResult pr = tk_memcard_build_paths(base_profiles_dir, profile_name,
                                           revision_key, slot_index, &paths);
    if (pr != TK_MC_OK) {
        return pr;
    }

    memset(slot, 0, sizeof(*slot));
    slot->slot_index = slot_index;
    (void)snprintf(slot->profile_name, sizeof(slot->profile_name), "%s", profile_name);
    (void)snprintf(slot->revision_key, sizeof(slot->revision_key), "%s", revision_key);
    slot->paths = paths;

    return tk_memcard_refresh_slot(slot);
}

TkMcResult tk_memcard_refresh_slot(TkMemcardSlot *slot) {
    if (!slot || !slot->paths.card_path[0]) {
        return TK_MC_ERR_INVALID_ARG;
    }

    uint8_t *scratch = (uint8_t *)malloc(TK_MC_IMAGE_SIZE);
    if (!scratch) {
        return TK_MC_ERR_IO;
    }

    TkMcInspection info;
    (void)tk_inspect_single_file_bytes(slot->paths.card_path, scratch, &info);
    tk_scan_backups(&slot->paths, &info);

    slot->last_inspection = info;
    slot->state = info.state;
    slot->read_only = info.is_read_only;
    slot->dirty = false;

    if (tk_mc_state_is_known_good(info.image_state)) {
        memcpy(slot->image, scratch, TK_MC_IMAGE_SIZE);
        slot->loaded = true;
    } else {
        slot->loaded = false;
    }

    free(scratch);
    return TK_MC_OK;
}

/* Rotate known-good live `card.mcr` into `.bak1` (shifting `.bak1->.bak2->.bak3`).
 * Never overwrites valid backups with a corrupt live card, and never removes
 * live `card.mcr` before the replacement rename executes. */
static TkMcResult tk_rotate_known_good_backup(const TkMcSlotPaths *paths) {
    if (!tk_file_exists_utf8(paths->card_path)) {
        return TK_MC_OK;
    }

    uint8_t *live_copy = (uint8_t *)malloc(TK_MC_IMAGE_SIZE);
    if (!live_copy) {
        return TK_MC_ERR_IO;
    }

    TkMcInspection live_info;
    (void)tk_inspect_single_file_bytes(paths->card_path, live_copy, &live_info);
    if (!tk_mc_state_is_known_good(live_info.image_state)) {
        /* Live card is corrupt or unformatted: preserve existing known-good backups! */
        free(live_copy);
        return TK_MC_OK;
    }

    /* Stage the copy of live card.mcr into a temp backup file and flush it first. */
    char bak_tmp[TK_MC_PATH_MAX];
    int n = snprintf(bak_tmp, sizeof(bak_tmp), "%s/card.mcr.bak1.tmp", paths->card_dir);
    if (n <= 0 || (size_t)n >= sizeof(bak_tmp)) {
        free(live_copy);
        return TK_MC_ERR_INVALID_PATH;
    }

    TkMcResult wr = tk_write_and_flush_file_utf8(bak_tmp, live_copy, TK_MC_IMAGE_SIZE);
    free(live_copy);
    if (wr != TK_MC_OK) {
        return wr;
    }

    /* Shift .bak2 -> .bak3, .bak1 -> .bak2 (oldest rolls off). */
    for (int i = TK_MC_MAX_BACKUPS - 1; i >= 1; --i) {
        if (tk_file_exists_utf8(paths->backup_paths[i - 1])) {
            TkMcResult mr = tk_atomic_replace_utf8(paths->backup_paths[i - 1],
                                                   paths->backup_paths[i]);
            if (mr != TK_MC_OK) {
                tk_delete_file_utf8(bak_tmp);
                return mr;
            }
        }
    }

    /* Publish new .bak1 atomically. */
    TkMcResult pub = tk_atomic_replace_utf8(bak_tmp, paths->backup_paths[0]);
    if (pub != TK_MC_OK) {
        tk_delete_file_utf8(bak_tmp);
        return pub;
    }
    return TK_MC_OK;
}

TkMcResult tk_memcard_commit_image(TkMemcardSlot *slot,
                                   const uint8_t *new_image,
                                   size_t size) {
    if (!slot || !new_image || !slot->paths.card_path[0]) {
        return TK_MC_ERR_INVALID_ARG;
    }

    /* Re-probe live file writability so removing read-only permissions recovers cleanly. */
    if (tk_file_is_readonly_utf8(slot->paths.card_path)) {
        slot->read_only = true;
        slot->state = TK_MC_READ_ONLY;
        return TK_MC_ERR_READ_ONLY;
    }
    slot->read_only = false;

    /* Validate candidate image BEFORE touching disk (preserves guest bytes untouched). */
    TkMcInspection cand_info;
    TkMcState cand_state = tk_memcard_classify_image(new_image, size, &cand_info);
    if (!tk_mc_state_is_known_good(cand_state)) {
        return (cand_state == TK_MC_UNFORMATTED) ? TK_MC_ERR_UNFORMATTED : TK_MC_ERR_CORRUPT;
    }

    TkMcResult dr = tk_ensure_dir_recursive_utf8(slot->paths.card_dir);
    if (dr != TK_MC_OK) {
        return dr;
    }

    /* Step 1: Write complete 128 KiB image to card.mcr.tmp and FlushFileBuffers/fsync.
     * If killed here, live card.mcr and all .bak1..bak3 remain 100% intact. */
    TkMcResult wr = tk_write_and_flush_file_utf8(slot->paths.tmp_path, new_image, size);
    if (wr != TK_MC_OK) {
        return wr;
    }

    /* Step 2: Rotate previous known-good live card.mcr into .bak1..bak3.
     * Live card.mcr is copied (never moved), so it stays present throughout. */
    TkMcResult br = tk_rotate_known_good_backup(&slot->paths);
    if (br != TK_MC_OK) {
        tk_delete_file_utf8(slot->paths.tmp_path);
        return br;
    }

    /* Step 3: Atomically replace card.mcr with flushed card.mcr.tmp. */
    TkMcResult rr = tk_atomic_replace_utf8(slot->paths.tmp_path, slot->paths.card_path);
    if (rr != TK_MC_OK) {
        tk_delete_file_utf8(slot->paths.tmp_path);
        return rr;
    }

    if (slot->image != new_image) {
        memcpy(slot->image, new_image, TK_MC_IMAGE_SIZE);
    }
    slot->loaded = true;
    slot->dirty = false;
    slot->state = cand_state;
    (void)tk_memcard_inspect_paths(&slot->paths, &slot->last_inspection);
    return TK_MC_OK;
}

TkMcResult tk_memcard_read_sector(const TkMemcardSlot *slot,
                                  uint32_t sector,
                                  uint8_t out_frame[TK_MC_FRAME_SIZE]) {
    if (!slot || !out_frame || sector >= TK_MC_FRAME_COUNT) {
        return TK_MC_ERR_INVALID_ARG;
    }
    if (!slot->loaded) {
        return TK_MC_ERR_MISSING;
    }
    memcpy(out_frame, slot->image + (size_t)sector * TK_MC_FRAME_SIZE, TK_MC_FRAME_SIZE);
    return TK_MC_OK;
}

TkMcResult tk_memcard_write_sector(TkMemcardSlot *slot,
                                   uint32_t sector,
                                   const uint8_t frame[TK_MC_FRAME_SIZE]) {
    if (!slot || !frame || sector >= TK_MC_FRAME_COUNT) {
        return TK_MC_ERR_INVALID_ARG;
    }
    if (tk_file_is_readonly_utf8(slot->paths.card_path)) {
        slot->read_only = true;
        slot->state = TK_MC_READ_ONLY;
        return TK_MC_ERR_READ_ONLY;
    }
    slot->read_only = false;
    if (!slot->loaded) {
        return TK_MC_ERR_MISSING;
    }
    memcpy(slot->image + (size_t)sector * TK_MC_FRAME_SIZE, frame, TK_MC_FRAME_SIZE);
    slot->dirty = true;
    return TK_MC_OK;
}

TkMcResult tk_memcard_flush_slot(TkMemcardSlot *slot) {
    if (!slot) {
        return TK_MC_ERR_INVALID_ARG;
    }
    if (!slot->dirty) {
        return TK_MC_OK;
    }
    return tk_memcard_commit_image(slot, slot->image, TK_MC_IMAGE_SIZE);
}

TkMcResult tk_memcard_format_slot(TkMemcardSlot *slot, bool user_confirmed) {
    if (!slot || !slot->paths.card_path[0]) {
        return TK_MC_ERR_INVALID_ARG;
    }
    if (!user_confirmed) {
        return TK_MC_ERR_CONFIRMATION_REQUIRED;
    }
    if (tk_file_is_readonly_utf8(slot->paths.card_path)) {
        slot->read_only = true;
        slot->state = TK_MC_READ_ONLY;
        return TK_MC_ERR_READ_ONLY;
    }
    slot->read_only = false;

    uint8_t *blank = (uint8_t *)malloc(TK_MC_IMAGE_SIZE);
    if (!blank) {
        return TK_MC_ERR_IO;
    }
    tk_memcard_format_image(blank);
    TkMcResult res = tk_memcard_commit_image(slot, blank, TK_MC_IMAGE_SIZE);
    free(blank);
    return res;
}

TkMcResult tk_memcard_restore_backup(TkMemcardSlot *slot,
                                     int backup_index,
                                     bool user_confirmed) {
    if (!slot || !slot->paths.card_path[0]) {
        return TK_MC_ERR_INVALID_ARG;
    }
    if (!user_confirmed) {
        return TK_MC_ERR_CONFIRMATION_REQUIRED;
    }
    if (backup_index < 0 || backup_index > TK_MC_MAX_BACKUPS) {
        return TK_MC_ERR_INVALID_ARG;
    }
    if (tk_file_is_readonly_utf8(slot->paths.card_path)) {
        slot->read_only = true;
        slot->state = TK_MC_READ_ONLY;
        return TK_MC_ERR_READ_ONLY;
    }
    slot->read_only = false;

    TkMcInspection cur_info;
    (void)tk_memcard_inspect_paths(&slot->paths, &cur_info);

    int chosen = backup_index;
    if (chosen == 0) {
        chosen = cur_info.best_backup_index;
        if (chosen == 0) {
            return TK_MC_ERR_NO_VALID_BACKUP;
        }
    }

    const char *bak_path = slot->paths.backup_paths[chosen - 1];
    uint8_t *buf = (uint8_t *)malloc(TK_MC_IMAGE_SIZE);
    if (!buf) {
        return TK_MC_ERR_IO;
    }

    TkMcInspection bak_info;
    (void)tk_inspect_single_file_bytes(bak_path, buf, &bak_info);
    if (!tk_mc_state_is_known_good(bak_info.image_state)) {
        free(buf);
        return TK_MC_ERR_NO_VALID_BACKUP;
    }

    TkMcResult dr = tk_ensure_dir_recursive_utf8(slot->paths.card_dir);
    if (dr != TK_MC_OK) {
        free(buf);
        return dr;
    }

    /* Atomic write of validated backup directly onto card.mcr via card.mcr.tmp.
     * Deliberately skips rotating a corrupt card.mcr into .bak1! */
    TkMcResult wr = tk_write_and_flush_file_utf8(slot->paths.tmp_path, buf, TK_MC_IMAGE_SIZE);
    if (wr != TK_MC_OK) {
        free(buf);
        return wr;
    }

    TkMcResult rr = tk_atomic_replace_utf8(slot->paths.tmp_path, slot->paths.card_path);
    if (rr != TK_MC_OK) {
        tk_delete_file_utf8(slot->paths.tmp_path);
        free(buf);
        return rr;
    }

    memcpy(slot->image, buf, TK_MC_IMAGE_SIZE);
    free(buf);
    slot->loaded = true;
    slot->dirty = false;
    slot->state = bak_info.image_state;
    (void)tk_memcard_inspect_paths(&slot->paths, &slot->last_inspection);
    return TK_MC_OK;
}

const char *tk_memcard_state_str(TkMcState state) {
    switch (state) {
        case TK_MC_VALID:       return "VALID";
        case TK_MC_BLANK:       return "BLANK";
        case TK_MC_UNFORMATTED: return "UNFORMATTED";
        case TK_MC_CORRUPT:     return "CORRUPT";
        case TK_MC_MISSING:     return "MISSING";
        case TK_MC_READ_ONLY:   return "READ_ONLY";
        case TK_MC_FULL:        return "FULL";
        default:                return "UNKNOWN";
    }
}
