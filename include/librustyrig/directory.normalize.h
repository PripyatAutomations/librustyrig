// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_DIRECTORY_NORMALIZE_H
#define LIBRUSTYRIG_DIRECTORY_NORMALIZE_H
/* Returns a newly allocated schema-1 snapshot (free with g_free()) or NULL.
 * Provider metadata is never treated as authorization for receiver control. */
char *rr_directory_spyserver_normalize(const char *json);
#endif
