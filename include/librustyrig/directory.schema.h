// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_DIRECTORY_SCHEMA_H
#define LIBRUSTYRIG_DIRECTORY_SCHEMA_H
#include <stdbool.h>
#include <stddef.h>
#include <librustyaxe/json.h>

#define RR_DIRECTORY_MAX_BODY (8u * 1024u * 1024u)
#define RR_DIRECTORY_MAX_ROWS 10000u

/* Shared canonical receiver-catalog schema-1 parsing.
 * expected_provider=NULL accepts any known provider; an absent provider is
 * legacy Kiwi. On success the caller owns the returned dict (dict_free).
 * No HTTP, SQLite, UI state or client preferences belong in this API. */
dict *rr_directory_schema_parse(const char *body, size_t size, const char *expected_provider);
bool rr_directory_schema_valid(const char *body, size_t size, const char *expected_provider);
#endif
