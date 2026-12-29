#include "tk_mod_registry.h"

#include <limits.h>
#include <stdio.h>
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
 * Built-in reversible presentation hook: tk_hud_inset
 * ========================================================================= */
static void hud_inset_on_activate(void *user_data) {
    TkModRegistry *reg = (TkModRegistry *)user_data;
    if (reg) {
        reg->hud_inset_active_flag = true;
    }
}

static void hud_inset_on_deactivate(void *user_data) {
    TkModRegistry *reg = (TkModRegistry *)user_data;
    if (reg) {
        reg->hud_inset_active_flag = false;
    }
}

static int hud_inset_callback(TkModHookContext *ctx, void *user_data) {
    TkModRegistry *reg = (TkModRegistry *)user_data;
    if (!reg || !ctx || !ctx->payload) {
        return 0; /* decline: state untouched */
    }
    TkHudPlacementContext *hud = (TkHudPlacementContext *)ctx->payload;
    if (hud->canvas_w <= 0 || hud->canvas_h <= 0 || hud->anchor_flags == 0u) {
        return 0; /* decline: state untouched */
    }
    int32_t ix = reg->hud_inset_cfg.inset_x_px;
    int32_t iy = reg->hud_inset_cfg.inset_y_px;
    if (ix < 0 || iy < 0 || (ix == 0 && iy == 0)) {
        return 0; /* decline: zero inset leaves state untouched */
    }

    /* Compute candidate placement in int64_t so large rects/insets cannot signed-overflow. */
    int64_t nx = (int64_t)hud->rect.x;
    int64_t ny = (int64_t)hud->rect.y;
    const int64_t nw = (int64_t)hud->rect.w;
    const int64_t nh = (int64_t)hud->rect.h;
    if ((hud->anchor_flags & TK_HUD_ANCHOR_LEFT) != 0u &&
        (hud->anchor_flags & TK_HUD_ANCHOR_RIGHT) == 0u) {
        nx += (int64_t)ix;
    } else if ((hud->anchor_flags & TK_HUD_ANCHOR_RIGHT) != 0u &&
               (hud->anchor_flags & TK_HUD_ANCHOR_LEFT) == 0u) {
        nx -= (int64_t)ix;
    }

    if ((hud->anchor_flags & TK_HUD_ANCHOR_TOP) != 0u &&
        (hud->anchor_flags & TK_HUD_ANCHOR_BOTTOM) == 0u) {
        ny += (int64_t)iy;
    } else if ((hud->anchor_flags & TK_HUD_ANCHOR_BOTTOM) != 0u &&
               (hud->anchor_flags & TK_HUD_ANCHOR_TOP) == 0u) {
        ny -= (int64_t)iy;
    }

    if (nx < 0 || ny < 0 || nw < 0 || nh < 0 ||
        nx > (int64_t)INT32_MAX || ny > (int64_t)INT32_MAX ||
        nx + nw > (int64_t)hud->canvas_w ||
        ny + nh > (int64_t)hud->canvas_h) {
        return 0; /* decline: would push HUD out of canvas, leave rect untouched */
    }

    hud->rect.x = (int32_t)nx;
    hud->rect.y = (int32_t)ny;
    return 1;
}

/* =========================================================================
 * Internal helpers
 * ========================================================================= */
static TkModHookEntry *find_hook_mut(TkModRegistry *reg, const char *id) {
    if (!reg || !id || !id[0]) {
        return NULL;
    }
    for (size_t i = 0; i < TK_MOD_MAX_HOOKS; ++i) {
        if (reg->hooks[i].occupied && strcmp(reg->hooks[i].id, id) == 0) {
            return &reg->hooks[i];
        }
    }
    return NULL;
}

static const TkModHookEntry *find_hook_const(const TkModRegistry *reg, const char *id) {
    if (!reg || !id || !id[0]) {
        return NULL;
    }
    for (size_t i = 0; i < TK_MOD_MAX_HOOKS; ++i) {
        if (reg->hooks[i].occupied && strcmp(reg->hooks[i].id, id) == 0) {
            return &reg->hooks[i];
        }
    }
    return NULL;
}

static bool copy_str_checked(char *dst, size_t dst_cap, const char *src) {
    if (!dst || !src || !src[0]) {
        return false;
    }
    size_t len = strlen(src);
    if (len >= dst_cap) {
        return false;
    }
    memcpy(dst, src, len + 1u);
    return true;
}

/* =========================================================================
 * Lifecycle
 * ========================================================================= */
void tk_mod_registry_init(TkModRegistry *reg) {
    if (!reg) {
        return;
    }
    memset(reg, 0, sizeof(*reg));
    reg->initialized = true;
    reg->faithful_mode = false;
    reg->hud_inset_cfg.inset_x_px = TK_HUD_INSET_DEFAULT_X_PX;
    reg->hud_inset_cfg.inset_y_px = TK_HUD_INSET_DEFAULT_Y_PX;
    reg->hud_inset_active_flag = false;

    const TkImageCatalogEntry *game_cat = tk_image_catalog_get(TK_IMG_MAIN_GAME);
    uint8_t game_sha256[TK_SHA256_BYTES];
    memset(game_sha256, 0, sizeof(game_sha256));
    if (game_cat) {
        const char *hex = (game_cat->expected_payload_sha256_hex && game_cat->expected_payload_sha256_hex[0])
            ? game_cat->expected_payload_sha256_hex
            : game_cat->expected_sha256_hex;
        (void)tk_sha256_from_hex(hex, game_sha256);
    }

    TkModHookDesc hud_desc;
    memset(&hud_desc, 0, sizeof(hud_desc));
    hud_desc.id = TK_HOOK_ID_HUD_INSET;
    hud_desc.name = "HUD Safe-Area Inset";
    hud_desc.kind = TK_HOOK_KIND_PRESENTATION;
    hud_desc.required_revision = TK_REVISION_US_19981013_UNCENSORED;
    hud_desc.target_image = TK_IMG_MAIN_GAME;
    hud_desc.target_va = game_cat ? game_cat->entry_pc : 0x800665E0u;
    hud_desc.guard_va = 0u;
    hud_desc.guard_len = 0u; /* whole active GAME.EXE digest by default */
    memcpy(hud_desc.expected_bytes_sha256, game_sha256, TK_SHA256_BYTES);
    hud_desc.default_enabled = false;
    hud_desc.enabled = false;
    hud_desc.replay_version_tag = TK_HOOK_REPLAY_TAG_HUD_INSET;
    hud_desc.declined_leaves_state_untouched = true;
    hud_desc.callback = hud_inset_callback;
    hud_desc.on_activate = hud_inset_on_activate;
    hud_desc.on_deactivate = hud_inset_on_deactivate;
    hud_desc.user_data = reg;

    (void)tk_mod_registry_register(reg, &hud_desc);
}

void tk_mod_registry_destroy(TkModRegistry *reg) {
    if (!reg) {
        return;
    }
    for (size_t i = 0; i < TK_MOD_MAX_HOOKS; ++i) {
        TkModHookEntry *e = &reg->hooks[i];
        if (e->occupied && e->enabled) {
            e->enabled = false;
            if (e->on_deactivate) {
                e->on_deactivate(e->user_data);
            }
        }
    }
    memset(reg, 0, sizeof(*reg));
}

/* =========================================================================
 * Registration & Guard Management
 * ========================================================================= */
TkModStatus tk_mod_registry_register(TkModRegistry *reg, const TkModHookDesc *desc) {
    if (!reg || !desc || !desc->id || !desc->name || !desc->callback) {
        return TK_MOD_ERR_INVALID_ARG;
    }
    if (desc->kind != TK_HOOK_KIND_PRESENTATION && desc->kind != TK_HOOK_KIND_GAMEPLAY) {
        return TK_MOD_ERR_INVALID_ARG;
    }
    if (!desc->declined_leaves_state_untouched) {
        return TK_MOD_ERR_CONTRACT_VIOLATION;
    }
    if (!desc->required_revision || !desc->required_revision[0] ||
        !desc->replay_version_tag || !desc->replay_version_tag[0] ||
        tk_sha256_is_zero(desc->expected_bytes_sha256)) {
        return TK_MOD_ERR_MISSING_GUARD;
    }
    if (desc->target_image == TK_IMG_NONE || (unsigned)desc->target_image >= (unsigned)TK_IMG_COUNT) {
        return TK_MOD_ERR_INVALID_ARG;
    }

    uint32_t phys_target = 0;
    if (desc->target_va != 0u) {
        if (!tk_addr_to_phys_ram(desc->target_va, &phys_target) || (phys_target & 3u) != 0u) {
            return TK_MOD_ERR_BAD_VA;
        }
    }

    uint32_t eff_guard_va = (desc->guard_va != 0u) ? desc->guard_va : desc->target_va;
    if (desc->guard_len > 0u) {
        uint32_t phys_guard = 0;
        if (eff_guard_va == 0u ||
            !tk_addr_to_phys_ram(eff_guard_va, &phys_guard) ||
            (uint64_t)phys_guard + (uint64_t)desc->guard_len > (uint64_t)TK_PS1_RAM_SIZE) {
            return TK_MOD_ERR_BAD_VA;
        }
    }

    if (find_hook_mut(reg, desc->id) != NULL) {
        return TK_MOD_ERR_DUPLICATE_ID;
    }

    TkModHookEntry *slot = NULL;
    for (size_t i = 0; i < TK_MOD_MAX_HOOKS; ++i) {
        if (!reg->hooks[i].occupied) {
            slot = &reg->hooks[i];
            break;
        }
    }
    if (!slot) {
        return TK_MOD_ERR_FULL;
    }

    memset(slot, 0, sizeof(*slot));
    if (!copy_str_checked(slot->id, sizeof(slot->id), desc->id) ||
        !copy_str_checked(slot->name, sizeof(slot->name), desc->name) ||
        !copy_str_checked(slot->required_revision, sizeof(slot->required_revision), desc->required_revision) ||
        !copy_str_checked(slot->replay_version_tag, sizeof(slot->replay_version_tag), desc->replay_version_tag)) {
        memset(slot, 0, sizeof(*slot));
        return TK_MOD_ERR_INVALID_ARG;
    }

    slot->occupied = true;
    slot->kind = desc->kind;
    slot->target_image = desc->target_image;
    slot->target_va = desc->target_va;
    slot->guard_va = eff_guard_va;
    slot->guard_len = desc->guard_len;
    memcpy(slot->expected_bytes_sha256, desc->expected_bytes_sha256, TK_SHA256_BYTES);
    slot->default_enabled = desc->default_enabled;
    slot->declined_leaves_state_untouched = desc->declined_leaves_state_untouched;
    slot->callback = desc->callback;
    slot->on_activate = desc->on_activate;
    slot->on_deactivate = desc->on_deactivate;
    slot->user_data = desc->user_data;
    slot->last_guard_status = TK_MOD_GUARD_IMAGE_NOT_ACTIVE;

    if (reg->faithful_mode) {
        slot->saved_enabled_before_faithful = desc->enabled;
        slot->enabled = false;
    } else {
        slot->enabled = desc->enabled;
        slot->saved_enabled_before_faithful = desc->enabled;
        if (slot->enabled && slot->on_activate) {
            slot->on_activate(slot->user_data);
        }
    }

    reg->hook_count++;
    return TK_MOD_OK;
}

const TkModHookEntry *tk_mod_registry_find(const TkModRegistry *reg, const char *id) {
    return find_hook_const(reg, id);
}

TkModStatus tk_mod_registry_set_hook_guard(TkModRegistry *reg,
                                           const char *id,
                                           uint32_t guard_va,
                                           uint32_t guard_len,
                                           const uint8_t expected_bytes_sha256[TK_SHA256_BYTES]) {
    TkModHookEntry *entry = find_hook_mut(reg, id);
    if (!entry) {
        return TK_MOD_ERR_NOT_FOUND;
    }
    if (!expected_bytes_sha256 || tk_sha256_is_zero(expected_bytes_sha256)) {
        return TK_MOD_ERR_MISSING_GUARD;
    }
    uint32_t eff_va = (guard_va != 0u) ? guard_va : entry->target_va;
    if (guard_len > 0u) {
        uint32_t phys = 0;
        if (eff_va == 0u ||
            !tk_addr_to_phys_ram(eff_va, &phys) ||
            (uint64_t)phys + (uint64_t)guard_len > (uint64_t)TK_PS1_RAM_SIZE) {
            return TK_MOD_ERR_BAD_VA;
        }
    }

    if (entry->enabled) {
        entry->enabled = false;
        if (entry->on_deactivate) {
            entry->on_deactivate(entry->user_data);
        }
    }
    entry->saved_enabled_before_faithful = false;
    entry->guard_va = eff_va;
    entry->guard_len = guard_len;
    memcpy(entry->expected_bytes_sha256, expected_bytes_sha256, TK_SHA256_BYTES);
    entry->verified_generation = 0u;
    entry->last_guard_status = TK_MOD_GUARD_IMAGE_NOT_ACTIVE;
    return TK_MOD_OK;
}

/* =========================================================================
 * Pre-flight guard verification
 * ========================================================================= */
TkModGuardStatus tk_mod_registry_verify_guard(TkModRegistry *reg,
                                              const TkImageRegistry *img_reg,
                                              const char *id,
                                              const uint8_t *live_ram,
                                              size_t ram_size) {
    TkModHookEntry *entry = find_hook_mut(reg, id);
    if (!entry) {
        return TK_MOD_GUARD_UNKNOWN_HOOK;
    }
    if (!entry->declined_leaves_state_untouched) {
        entry->last_guard_status = TK_MOD_GUARD_CONTRACT_VIOLATION;
        entry->guard_failures++;
        return TK_MOD_GUARD_CONTRACT_VIOLATION;
    }
    if (!img_reg || strcmp(img_reg->revision_id, entry->required_revision) != 0) {
        entry->last_guard_status = TK_MOD_GUARD_REVISION_MISMATCH;
        entry->guard_failures++;
        return TK_MOD_GUARD_REVISION_MISMATCH;
    }

    TkImageSlot active;
    if (!tk_image_registry_get_active_program(img_reg, entry->target_image, &active)) {
        entry->last_guard_status = TK_MOD_GUARD_IMAGE_NOT_ACTIVE;
        entry->guard_failures++;
        return TK_MOD_GUARD_IMAGE_NOT_ACTIVE;
    }

    uint32_t img_start = active.phys_start;
    uint32_t img_end = active.phys_start + active.size;

    if (entry->target_va != 0u) {
        uint32_t phys_target = 0;
        if (!tk_addr_to_phys_ram(entry->target_va, &phys_target) ||
            phys_target < img_start || phys_target >= img_end) {
            entry->last_guard_status = TK_MOD_GUARD_VA_OUT_OF_RANGE;
            entry->guard_failures++;
            return TK_MOD_GUARD_VA_OUT_OF_RANGE;
        }
    }

    if (entry->guard_len > 0u) {
        uint32_t phys_guard = 0;
        if (!tk_addr_to_phys_ram(entry->guard_va, &phys_guard)) {
            entry->last_guard_status = TK_MOD_GUARD_VA_OUT_OF_RANGE;
            entry->guard_failures++;
            return TK_MOD_GUARD_VA_OUT_OF_RANGE;
        }
        uint64_t guard_end = (uint64_t)phys_guard + (uint64_t)entry->guard_len;
        if (phys_guard < img_start || guard_end > (uint64_t)img_end) {
            entry->last_guard_status = TK_MOD_GUARD_VA_OUT_OF_RANGE;
            entry->guard_failures++;
            return TK_MOD_GUARD_VA_OUT_OF_RANGE;
        }
        if (!live_ram || guard_end > (uint64_t)ram_size) {
            entry->last_guard_status = TK_MOD_GUARD_NO_RAM;
            entry->guard_failures++;
            return TK_MOD_GUARD_NO_RAM;
        }
        uint8_t digest[TK_SHA256_BYTES];
        tk_sha256_compute(live_ram + phys_guard, entry->guard_len, digest);
        if (!tk_sha256_equal(digest, entry->expected_bytes_sha256)) {
            entry->last_guard_status = TK_MOD_GUARD_DIGEST_MISMATCH;
            entry->guard_failures++;
            return TK_MOD_GUARD_DIGEST_MISMATCH;
        }
    } else {
        /* Whole active image digest guard. */
        if (live_ram) {
            if ((uint64_t)img_end > (uint64_t)ram_size) {
                entry->last_guard_status = TK_MOD_GUARD_NO_RAM;
                entry->guard_failures++;
                return TK_MOD_GUARD_NO_RAM;
            }
            uint8_t digest[TK_SHA256_BYTES];
            tk_sha256_compute(live_ram + img_start, active.size, digest);
            if (!tk_sha256_equal(digest, active.live_digest_sha256) ||
                !tk_sha256_equal(digest, entry->expected_bytes_sha256)) {
                entry->last_guard_status = TK_MOD_GUARD_DIGEST_MISMATCH;
                entry->guard_failures++;
                return TK_MOD_GUARD_DIGEST_MISMATCH;
            }
        } else {
            if (!tk_sha256_equal(active.live_digest_sha256, entry->expected_bytes_sha256)) {
                entry->last_guard_status = TK_MOD_GUARD_DIGEST_MISMATCH;
                entry->guard_failures++;
                return TK_MOD_GUARD_DIGEST_MISMATCH;
            }
        }
    }

    entry->last_guard_status = TK_MOD_GUARD_OK;
    entry->verified_generation = active.generation;
    return TK_MOD_GUARD_OK;
}

/* =========================================================================
 * Enable / Disable & Faithful Mode
 * ========================================================================= */
TkModStatus tk_mod_registry_set_enabled(TkModRegistry *reg,
                                        const TkImageRegistry *img_reg,
                                        const char *id,
                                        bool enable,
                                        const uint8_t *live_ram,
                                        size_t ram_size) {
    TkModHookEntry *entry = find_hook_mut(reg, id);
    if (!entry) {
        return TK_MOD_ERR_NOT_FOUND;
    }

    if (enable) {
        if (reg->faithful_mode) {
            return TK_MOD_ERR_FAITHFUL_MODE;
        }
        if (img_reg) {
            TkModGuardStatus gs = tk_mod_registry_verify_guard(reg, img_reg, id, live_ram, ram_size);
            if (gs != TK_MOD_GUARD_OK) {
                return TK_MOD_ERR_GUARD_FAILED;
            }
        }
        bool was_enabled = entry->enabled;
        entry->enabled = true;
        entry->saved_enabled_before_faithful = true;
        if (!was_enabled && entry->on_activate) {
            entry->on_activate(entry->user_data);
        }
    } else {
        bool was_enabled = entry->enabled;
        entry->enabled = false;
        entry->saved_enabled_before_faithful = false;
        if (was_enabled && entry->on_deactivate) {
            entry->on_deactivate(entry->user_data);
        }
    }
    return TK_MOD_OK;
}

void tk_mod_registry_set_faithful_mode(TkModRegistry *reg, bool faithful) {
    if (!reg) {
        return;
    }
    if (reg->faithful_mode == faithful) {
        return; /* idempotent: never clobber saved_enabled_before_faithful */
    }

    if (faithful) {
        reg->faithful_mode = true;
        for (size_t i = 0; i < TK_MOD_MAX_HOOKS; ++i) {
            TkModHookEntry *e = &reg->hooks[i];
            if (!e->occupied) {
                continue;
            }
            e->saved_enabled_before_faithful = e->enabled;
            if (e->enabled) {
                e->enabled = false;
                if (e->on_deactivate) {
                    e->on_deactivate(e->user_data);
                }
            }
        }
    } else {
        reg->faithful_mode = false;
        for (size_t i = 0; i < TK_MOD_MAX_HOOKS; ++i) {
            TkModHookEntry *e = &reg->hooks[i];
            if (!e->occupied) {
                continue;
            }
            bool restore = e->saved_enabled_before_faithful;
            if (restore && !e->enabled) {
                e->enabled = true;
                if (e->on_activate) {
                    e->on_activate(e->user_data);
                }
            }
        }
    }
}

bool tk_mod_registry_is_faithful_mode(const TkModRegistry *reg) {
    return reg ? reg->faithful_mode : false;
}

/* Process-default singleton registry (thread-safe one-time init) */
static TkModRegistry g_default_mod_registry;
#ifdef _WIN32
static INIT_ONCE g_default_mod_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK default_mod_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    tk_mod_registry_init(&g_default_mod_registry);
    return TRUE;
}
TkModRegistry *tk_mod_default_registry(void) {
    InitOnceExecuteOnce(&g_default_mod_once, default_mod_init_cb, NULL, NULL);
    return &g_default_mod_registry;
}
#else
static pthread_once_t g_default_mod_once = PTHREAD_ONCE_INIT;
static void default_mod_init_cb(void) {
    tk_mod_registry_init(&g_default_mod_registry);
}
TkModRegistry *tk_mod_default_registry(void) {
    pthread_once(&g_default_mod_once, default_mod_init_cb);
    return &g_default_mod_registry;
}
#endif

void tk_mod_set_faithful_mode(bool faithful) {
    tk_mod_registry_set_faithful_mode(tk_mod_default_registry(), faithful);
}

bool tk_mod_is_faithful_mode(void) {
    return tk_mod_registry_is_faithful_mode(tk_mod_default_registry());
}

/* =========================================================================
 * Active queries, replay version tags, and guarded invocation
 * ========================================================================= */
bool tk_mod_registry_is_hook_active(const TkModRegistry *reg, const char *id) {
    if (!reg || reg->faithful_mode) {
        return false;
    }
    const TkModHookEntry *entry = find_hook_const(reg, id);
    return entry != NULL && entry->enabled;
}

bool tk_mod_registry_has_active_gameplay_mods(const TkModRegistry *reg) {
    if (!reg || reg->faithful_mode) {
        return false;
    }
    for (size_t i = 0; i < TK_MOD_MAX_HOOKS; ++i) {
        const TkModHookEntry *e = &reg->hooks[i];
        if (e->occupied && e->enabled && e->kind == TK_HOOK_KIND_GAMEPLAY) {
            return true;
        }
    }
    return false;
}

bool tk_mod_registry_format_replay_tag(const TkModRegistry *reg,
                                       char *buf,
                                       size_t buf_cap,
                                       size_t *out_len) {
    if (!reg) {
        return false;
    }
    size_t pos = 0u;
    bool overflow = false;

    const char *prefix = reg->faithful_mode
                             ? "faithful:" TK_REVISION_US_19981013_UNCENSORED
                             : (tk_mod_registry_has_active_gameplay_mods(reg)
                                    ? "modded-gameplay:" TK_REVISION_US_19981013_UNCENSORED
                                    : "stock-sim:" TK_REVISION_US_19981013_UNCENSORED);

    char *init_dst = (buf && buf_cap > 0u) ? buf : NULL;
    size_t init_cap = (buf && buf_cap > 0u) ? buf_cap : 0u;
    int n = snprintf(init_dst, init_cap, "%s", prefix);
    if (n < 0) {
        return false;
    }
    pos = (size_t)n;
    if (!buf || pos >= buf_cap) {
        overflow = true;
    }

    if (!reg->faithful_mode) {
        for (size_t i = 0; i < TK_MOD_MAX_HOOKS; ++i) {
            const TkModHookEntry *e = &reg->hooks[i];
            if (!e->occupied || !e->enabled) {
                continue;
            }
            char *dst = (buf && pos < buf_cap) ? (buf + pos) : NULL;
            size_t avail = (buf && pos < buf_cap) ? (buf_cap - pos) : 0u;
            int added = snprintf(dst, avail, "+%s", e->replay_version_tag);
            if (added < 0) {
                return false;
            }
            pos += (size_t)added;
            if (!buf || pos >= buf_cap) {
                overflow = true;
            }
        }
    }

    if (out_len) {
        *out_len = pos;
    }
    return buf != NULL && !overflow;
}

TkModInvokeResult tk_mod_registry_invoke(TkModRegistry *reg,
                                         const TkImageRegistry *img_reg,
                                         const char *id,
                                         const uint8_t *live_ram,
                                         size_t ram_size,
                                         TkModHookContext *ctx) {
    TkModHookEntry *entry = find_hook_mut(reg, id);
    if (!entry) {
        return TK_MOD_INVOKE_NOT_FOUND;
    }

    if (reg->faithful_mode) {
        entry->faithful_skips++;
        return TK_MOD_INVOKE_DECLINED_FAITHFUL;
    }

    if (!entry->enabled) {
        entry->declined++;
        return TK_MOD_INVOKE_DECLINED_DISABLED;
    }

    TkModGuardStatus gs = tk_mod_registry_verify_guard(reg, img_reg, id, live_ram, ram_size);
    if (gs != TK_MOD_GUARD_OK) {
        entry->declined++;
        return TK_MOD_INVOKE_DECLINED_GUARD;
    }

    TkModHookContext local_ctx;
    TkModHookContext *call_ctx = ctx ? ctx : &local_ctx;
    if (!ctx) {
        memset(&local_ctx, 0, sizeof(local_ctx));
    }

    if (img_reg) {
        uint32_t key_pc = (call_ctx->pc != 0u) ? call_ctx->pc : entry->target_va;
        if (key_pc != 0u) {
            /* Guard already verified live RAM above; pass live_ram=NULL to avoid double full-image SHA-256. */
            (void)tk_image_registry_build_dispatch_key(img_reg, key_pc, NULL, 0u,
                                                       &call_ctx->active_key, NULL);
        }
    }

    entry->invokes++;
    int rc = entry->callback(call_ctx, entry->user_data);
    if (rc != 0) {
        entry->handled++;
        return TK_MOD_INVOKE_HANDLED;
    }

    entry->declined++;
    return TK_MOD_INVOKE_DECLINED_CALLBACK;
}

/* =========================================================================
 * Built-in reversible presentation hook helpers: tk_hud_inset
 * ========================================================================= */
TkModStatus tk_mod_hud_inset_set_config(TkModRegistry *reg,
                                        int32_t inset_x_px,
                                        int32_t inset_y_px) {
    if (!reg) {
        return TK_MOD_ERR_INVALID_ARG;
    }
    if (inset_x_px < 0 || inset_x_px > TK_HUD_INSET_MAX_X_PX ||
        inset_y_px < 0 || inset_y_px > TK_HUD_INSET_MAX_Y_PX) {
        return TK_MOD_ERR_INVALID_ARG;
    }
    reg->hud_inset_cfg.inset_x_px = inset_x_px;
    reg->hud_inset_cfg.inset_y_px = inset_y_px;
    return TK_MOD_OK;
}

void tk_mod_hud_inset_get_effective(const TkModRegistry *reg,
                                    int32_t *out_inset_x_px,
                                    int32_t *out_inset_y_px) {
    int32_t x = 0;
    int32_t y = 0;
    if (reg && tk_mod_registry_is_hook_active(reg, TK_HOOK_ID_HUD_INSET)) {
        x = reg->hud_inset_cfg.inset_x_px;
        y = reg->hud_inset_cfg.inset_y_px;
    }
    if (out_inset_x_px) {
        *out_inset_x_px = x;
    }
    if (out_inset_y_px) {
        *out_inset_y_px = y;
    }
}

TkModInvokeResult tk_mod_hud_inset_apply(TkModRegistry *reg,
                                         const TkImageRegistry *img_reg,
                                         const uint8_t *live_ram,
                                         size_t ram_size,
                                         TkHudPlacementContext *hud_ctx) {
    if (!reg || !hud_ctx) {
        return TK_MOD_INVOKE_DECLINED_CALLBACK;
    }
    TkModHookContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.guest_cpu = NULL;
    ctx.payload = hud_ctx;
    const TkModHookEntry *entry = tk_mod_registry_find(reg, TK_HOOK_ID_HUD_INSET);
    ctx.pc = entry ? entry->target_va : 0u;
    return tk_mod_registry_invoke(reg, img_reg, TK_HOOK_ID_HUD_INSET,
                                  live_ram, ram_size, &ctx);
}

/* =========================================================================
 * Diagnostic names
 * ========================================================================= */
