// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_DIRECTORY_NORMALIZE_H
#define LIBRUSTYRIG_DIRECTORY_NORMALIZE_H
/* Returns a newly allocated schema-1 snapshot (free with g_free()) or NULL.
 * Provider metadata is never treated as authorization for receiver control. */
char *rr_directory_spyserver_normalize(const char *json);
/* Canonical schema-1 JSON from public upstream directories. Owned with g_free().
 * Supports fmdx, ubersdr, sdrlist, sdrx, cqdx, receiverbook, rbkiwi.
 * A failed/empty normalization returns NULL, preserving last-good cache. */
char *rr_directory_public_normalize(const char *provider, const char *raw);

/* Receiverbook's legacy embedded OpenWebRX HTML feed uses a distinct
 * provider and must never be mistaken for a permission to connect. */
char *rr_directory_receiverbook_openwebrx_normalize(const char *html);

#endif
