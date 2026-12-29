#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum TkDiscStatus {
    TK_DISC_OK = 0,
    TK_DISC_ERR_IO,
    TK_DISC_ERR_UNSAFE_PATH,
    TK_DISC_ERR_INVALID_FORMAT,
    TK_DISC_ERR_MISSING_PARENT_CHD,
    TK_DISC_ERR_MISSING_TRACK_FILE,
    TK_DISC_ERR_TRACK_COUNT_MISMATCH,
    TK_DISC_ERR_TRACK_MODE_MISMATCH,
    TK_DISC_ERR_TRACK_LENGTH_MISMATCH,
    TK_DISC_ERR_PREGAP_MISMATCH,
    TK_DISC_ERR_TRACK_HASH_MISMATCH,
    TK_DISC_ERR_DISC_HASH_MISMATCH,
    TK_DISC_ERR_TOC_FP_MISMATCH,
    TK_DISC_ERR_ISO_ERROR,
    TK_DISC_ERR_EXE_HASH_MISMATCH,
    TK_DISC_ERR_WRONG_REVISION,
    TK_DISC_ERR_CANCELLED,
    TK_DISC_ERR_LIBCHDR_MISSING
} TkDiscStatus;

typedef bool (*TkDiscProgressFn)(void *userdata, int track_index, int track_count,
                                 uint64_t bytes_done, uint64_t bytes_total, const char *stage);

typedef struct TkDiscVerifyResult {
    TkDiscStatus status;
    int failing_track; /* 1-based or 0 if N/A */
    char title_key[64]; /* "tk-us-19981013-uncensored" */
    char disc_sha256[65];
    char toc_fp[65];
    char error_detail[512];
} TkDiscVerifyResult;

/* Read-only fast pre-check (format, bounds, CUE path safety, CHD header/parent, track count) */
TkDiscStatus tk_disc_inspect_readonly(const char *input_path_utf8,
                                      const char *libchdr_dll_utf8,
                                      TkDiscVerifyResult *out_result);

/* Full verify AND normalize into canonical single-BIN + generated CUE in out_dir_utf8.
   If out_dir_utf8 is NULL, verifies in-place without writing output. */
TkDiscStatus tk_disc_normalize_and_verify(const char *input_path_utf8,
                                          const char *out_dir_utf8,
                                          const char *libchdr_dll_utf8,
                                          TkDiscProgressFn progress_cb,
                                          void *progress_userdata,
                                          TkDiscVerifyResult *out_result);

/* Extract a verified ISO9660 file from canonical single-BIN game.bin (2352-byte MODE2/2352 sectors). */
TkDiscStatus tk_disc_extract_iso_file(const char *canonical_bin_utf8,
                                      const char *iso_path,
                                      uint8_t **out_buf,
                                      size_t *out_size,
                                      char *err_buf, size_t err_cap);

const char *tk_disc_status_string(TkDiscStatus status);

#ifdef __cplusplus
}
#endif
