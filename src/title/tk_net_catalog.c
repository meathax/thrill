/* tk_net_catalog.c - which computers may meet in a match.
 *
 * The engine refuses every match of a title that does not say so (netplay_host_startup.hpp). Ours
 * plays by integer arithmetic of the emulated machine alone; everything that differs between two PCs
 * is pinned by tk_match_profile.h. What was tried: 64-bit PCs with the same program, 2 to 4 players,
 * with and without rollback. The engine itself compares the program and the disc of all players.
 */
#if defined(PSX_HAS_RECOMP_NET)
#include <string.h>

#include "mod_plugins.h"
#include "netplay_host_catalog.h"
#include "psx_sha256.h"

static int profiles(const PSXModNetplayHostStartup *in, PSXHostProfileCatalog *out)
{
    static PSXHostProfileRule rule;
    static const char name[] = "thrillkill.match", policy[] = "thrillkill.match/v1;x64;same-program;2-4-players";
    if (!out) return 0;
    out->rules = 0;
    out->count = 0;
    if (!in || in->cpu.architecture != PSX_HOST_ARCH_X64 || in->observer || in->slot_count < 2 || in->slot_count > 4) return 0;
    memset(&rule, 0, sizeof rule);
    memcpy(rule.profile, name, sizeof name);
    rule.revision = 1;
    rule.priority = 1;
    rule.flags = PSX_HOST_PROFILE_PORTABLE;
    rule.implementation_count = 1;
    rule.implementations[0].backend = in->compiled_backends;
    rule.implementations[0].architectures = 1u << PSX_HOST_ARCH_X64;
    psx_sha256_compute((const uint8_t *)policy, sizeof policy - 1, rule.qualification);
    out->rules = &rule;
    out->count = 1;
    return 1;
}

/* The engine keeps the first catalogue it gets. This one is the title's own, so it comes before
 * any that a test build brings along: 200 is earlier than a constructor without a number. */
__attribute__((constructor(200))) static void tk_net_catalog_register(void)
{
    (void)psx_mod_register_vanilla_host_profiles(profiles);
}
#else
typedef int tk_net_catalog_unused;
#endif
