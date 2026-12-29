/*
 * tk_bootstrap.c -- Minimal title bootstrap anchor for Thrill Kill (USA Full Uncensored SLUS-00752, 1998-10-13).
 *
 * Enforces compile-time build invariants (Port 1 SCPH-1070 multitap capacity)
 * without altering guest behavior or registering undeclared mod plugin IDs.
 */

#include <stdint.h>

#if !defined(PSX_MAX_PLAYERS) || (PSX_MAX_PLAYERS < 5)
#error "Thrill Kill requires PSX_MAX_PLAYERS >= 5 so Port 1 SCPH-1070 multitap support compiles in."
#endif

const char *tk_bootstrap_title_key(void) {
    return "tk-us-19981013-uncensored";
}
