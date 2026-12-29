// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_LV2_WORKER_LIMITS_H
#define RR_LV2_WORKER_LIMITS_H
/* Shared bounds for the independent native LV2 compiler and subprocess.
 * Worker deliberately does not include graph compiler or manager headers. */
#define RR_LV2_CHAIN_MAX 16u
#define RR_LV2_EDGE_MAX 64u
#define RR_LV2_RECIPE_MAX 1023u
#endif
