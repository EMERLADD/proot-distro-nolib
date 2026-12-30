/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PDN_PROFILE_H
#define PDN_PROFILE_H
#include <stdint.h>
#include "syscall/sysnum.h"

/* Single-threaded tracer. Only entries actually translated are visible. */
typedef struct {
	uint64_t stops, events, sigsys, fallbacks, bindings, comparisons;
	uint64_t entries[PR_NB_SYSNUM], exits[PR_NB_SYSNUM], traps[PR_NB_SYSNUM];
} PdnProfile;
extern PdnProfile *pdn_profile;
#endif
