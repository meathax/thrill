#ifndef TK_MOD_REGISTRY_H
#define TK_MOD_REGISTRY_H

#include "tk_image_registry.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TK_MOD_MAX_HOOKS               64u
#define TK_MOD_ID_MAX                  64u
#define TK_MOD_NAME_MAX                96u
#define TK_MOD_REPLAY_TAG_MAX          96u

#define TK_HOOK_ID_HUD_INSET           "tk_hud_inset"
#define TK_HOOK_REPLAY_TAG_HUD_INSET   "tk-us-19981013-uncensored:pres-hud-inset-v1"

#define TK_HUD_INSET_DEFAULT_X_PX      32
#define TK_HUD_INSET_DEFAULT_Y_PX      18
#define TK_HUD_INSET_MAX_X_PX          240
#define TK_HUD_INSET_MAX_Y_PX          135

#define TK_HUD_ANCHOR_LEFT             (1u << 0)
#define TK_HUD_ANCHOR_RIGHT            (1u << 1)
#define TK_HUD_ANCHOR_TOP              (1u << 2)
#define TK_HUD_ANCHOR_BOTTOM           (1u << 3)

typedef enum TkHookKind {
    TK_HOOK_KIND_PRESENTATION = 0, /* Visual/UI/HUD only; never modifies guest simulation */
    TK_HOOK_KIND_GAMEPLAY     = 1  /* Modifies guest gameplay logic; alters replay parity */
} TkHookKind;

typedef enum TkModStatus {
    TK_MOD_OK                     = 0,
    TK_MOD_ERR_INVALID_ARG        = 1,
    TK_MOD_ERR_DUPLICATE_ID       = 2,
    TK_MOD_ERR_FULL               = 3,
    TK_MOD_ERR_NOT_FOUND          = 4,
    TK_MOD_ERR_CONTRACT_VIOLATION = 5,
    TK_MOD_ERR_MISSING_GUARD      = 6,
    TK_MOD_ERR_BAD_VA             = 7,
    TK_MOD_ERR_FAITHFUL_MODE      = 8,
    TK_MOD_ERR_GUARD_FAILED       = 9
} TkModStatus;

typedef enum TkModGuardStatus {
    TK_MOD_GUARD_OK                 = 0,
    TK_MOD_GUARD_UNKNOWN_HOOK       = 1,
    TK_MOD_GUARD_CONTRACT_VIOLATION = 2,
    TK_MOD_GUARD_REVISION_MISMATCH  = 3,
    TK_MOD_GUARD_IMAGE_NOT_ACTIVE   = 4,
    TK_MOD_GUARD_VA_OUT_OF_RANGE    = 5,
    TK_MOD_GUARD_NO_RAM             = 6,
    TK_MOD_GUARD_DIGEST_MISMATCH    = 7
} TkModGuardStatus;

typedef enum TkModInvokeResult {
    TK_MOD_INVOKE_HANDLED           =  1,
    TK_MOD_INVOKE_DECLINED_CALLBACK =  0,
    TK_MOD_INVOKE_DECLINED_DISABLED = -1,
    TK_MOD_INVOKE_DECLINED_FAITHFUL = -2,
    TK_MOD_INVOKE_DECLINED_GUARD    = -3,
    TK_MOD_INVOKE_NOT_FOUND         = -4
} TkModInvokeResult;

typedef struct TkHudRect {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} TkHudRect;

typedef struct TkHudPlacementContext {
    TkHudRect rect;                 /* in/out HUD element bounds in output canvas space */
    uint32_t  anchor_flags;         /* bitmask of TK_HUD_ANCHOR_* */
    int32_t   canvas_w;
    int32_t   canvas_h;
    uint32_t  guest_state_checksum; /* immutable read-only guest parity tag */
} TkHudPlacementContext;

typedef struct TkHudInsetConfig {
    int32_t inset_x_px;
    int32_t inset_y_px;
} TkHudInsetConfig;

typedef struct TkModHookContext {
    void         *guest_cpu;
    void         *payload;
    uint32_t      pc;
    TkDispatchKey active_key;
} TkModHookContext;

/* Hook callback contract (MOD_FUNCTION_REPLACEMENTS.md):
 * - Return nonzero ONLY after completing all caller-visible effects.
 * - Return 0 to decline; a declined call MUST leave guest and host state untouched. */
typedef int (*TkModHookFn)(TkModHookContext *ctx, void *user_data);
typedef void (*TkModLifecycleFn)(void *user_data);

typedef struct TkModHookDesc {
    const char       *id;
    const char       *name;
    TkHookKind        kind;
    const char       *required_revision;
    TkProgramId       target_image;
    uint32_t          target_va;
    uint32_t          guard_va;  /* 0 => defaults to target_va */
    uint32_t          guard_len; /* 0 => full active target_image digest; >0 => [guard_va, guard_va+guard_len) */
    uint8_t           expected_bytes_sha256[TK_SHA256_BYTES];
    bool              default_enabled;
    bool              enabled;
    const char       *replay_version_tag;
    bool              declined_leaves_state_untouched; /* MUST be true */
    TkModHookFn       callback;
    TkModLifecycleFn  on_activate;
    TkModLifecycleFn  on_deactivate;
    void             *user_data;
} TkModHookDesc;

typedef struct TkModHookEntry {
    bool              occupied;
    char              id[TK_MOD_ID_MAX];
    char              name[TK_MOD_NAME_MAX];
    TkHookKind        kind;
    char              required_revision[TK_REVISION_ID_MAX];
    TkProgramId       target_image;
    uint32_t          target_va;
    uint32_t          guard_va;
    uint32_t          guard_len;
    uint8_t           expected_bytes_sha256[TK_SHA256_BYTES];
    bool              default_enabled;
    bool              enabled;
    bool              saved_enabled_before_faithful;
    char              replay_version_tag[TK_MOD_REPLAY_TAG_MAX];
    bool              declined_leaves_state_untouched;
    TkModHookFn       callback;
    TkModLifecycleFn  on_activate;
    TkModLifecycleFn  on_deactivate;
    void             *user_data;

    TkModGuardStatus  last_guard_status;
    uint64_t          verified_generation;
    uint64_t          invokes;
    uint64_t          handled;
    uint64_t          declined;
    uint64_t          guard_failures;
    uint64_t          faithful_skips;
} TkModHookEntry;

typedef struct TkModRegistry {
    bool             initialized;
    bool             faithful_mode;
    TkModHookEntry   hooks[TK_MOD_MAX_HOOKS];
    size_t           hook_count;
    TkHudInsetConfig hud_inset_cfg;
    bool             hud_inset_active_flag;
} TkModRegistry;

/* Registry lifecycle (automatically registers built-in reversible tk_hud_inset hook) */
void tk_mod_registry_init(TkModRegistry *reg);
void tk_mod_registry_destroy(TkModRegistry *reg);

/* Hook registration and inspection */
TkModStatus           tk_mod_registry_register(TkModRegistry *reg, const TkModHookDesc *desc);
const TkModHookEntry *tk_mod_registry_find(const TkModRegistry *reg, const char *id);

/* Update a hook's expected guard span and SHA-256 digest (disables hook until re-verified) */
TkModStatus tk_mod_registry_set_hook_guard(TkModRegistry *reg,
                                           const char *id,
                                           uint32_t guard_va,
                                           uint32_t guard_len,
                                           const uint8_t expected_bytes_sha256[TK_SHA256_BYTES]);

/* Pre-flight guard verification against active image & live RAM */
TkModGuardStatus tk_mod_registry_verify_guard(TkModRegistry *reg,
                                              const TkImageRegistry *img_reg,
                                              const char *id,
                                              const uint8_t *live_ram,
                                              size_t ram_size);

/* Enable / disable individual hooks (enforces faithful mode & pre-flight guard) */
TkModStatus tk_mod_registry_set_enabled(TkModRegistry *reg,
                                        const TkImageRegistry *img_reg,
                                        const char *id,
                                        bool enable,
                                        const uint8_t *live_ram,
                                        size_t ram_size);

/* Faithful mode: disables ALL non-faithful gameplay and presentation enhancements
 * in one atomic toggle, and cleanly restores prior enabled state when turned off. */
void tk_mod_registry_set_faithful_mode(TkModRegistry *reg, bool faithful);
bool tk_mod_registry_is_faithful_mode(const TkModRegistry *reg);

/* Process-default registry convenience wrappers */
TkModRegistry *tk_mod_default_registry(void);
void           tk_mod_set_faithful_mode(bool faithful);
bool           tk_mod_is_faithful_mode(void);

/* Query active status & parity impact */
bool tk_mod_registry_is_hook_active(const TkModRegistry *reg, const char *id);
bool tk_mod_registry_has_active_gameplay_mods(const TkModRegistry *reg);
bool tk_mod_registry_format_replay_tag(const TkModRegistry *reg,
                                       char *buf,
                                       size_t buf_cap,
                                       size_t *out_len);

/* Guarded hook invocation */
TkModInvokeResult tk_mod_registry_invoke(TkModRegistry *reg,
                                         const TkImageRegistry *img_reg,
                                         const char *id,
                                         const uint8_t *live_ram,
                                         size_t ram_size,
                                         TkModHookContext *ctx);

/* Built-in reversible presentation hook: tk_hud_inset */
TkModStatus tk_mod_hud_inset_set_config(TkModRegistry *reg,
                                        int32_t inset_x_px,
                                        int32_t inset_y_px);
void tk_mod_hud_inset_get_effective(const TkModRegistry *reg,
                                    int32_t *out_inset_x_px,
                                    int32_t *out_inset_y_px);
TkModInvokeResult tk_mod_hud_inset_apply(TkModRegistry *reg,
                                         const TkImageRegistry *img_reg,
                                         const uint8_t *live_ram,
                                         size_t ram_size,
                                         TkHudPlacementContext *hud_ctx);

#ifdef __cplusplus
}
#endif

#endif /* TK_MOD_REGISTRY_H */
