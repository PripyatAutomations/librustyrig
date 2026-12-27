// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_BLOCK_PLUGIN_DISCOVERY_H
#define LIBRUSTYRIG_BLOCK_PLUGIN_DISCOVERY_H
#include <glib.h>
#include <librustyrig/block.plugin.h>
/* Scan ONE explicitly trusted directory. No graph/script-supplied paths,
 * symlinks or network fetching. Provider slug is a portable filename token.
 * Files: rrblock-<slug>-<major>.<minor>.<patch>.<G_MODULE_SUFFIX>
 * Discovery does not execute any candidate module code.
 * Returns descending semantic versions; caller owns the GPtrArray. */
typedef struct {
   char *path;
   guint major,minor,patch;
} rr_block_plugin_candidate_t;
GPtrArray *rr_block_plugin_discover(const char *directory,const char *slug);
/* Read-only inventory of all versioned native module filenames. The scan
 * NEVER dlopens modules; a separate explicit stage operation validates ABI.
 * Paths are resolved from RR_BLOCK_PLUGIN_DIR if absolute, otherwise the
 * compiled system plugin directory. Caller owns each returned array. */
typedef struct {
   char *slug, *path;
   guint major, minor, patch;
} rr_block_plugin_inventory_item_t;
GPtrArray *rr_block_plugin_discover_all(const char *directory);
char *rr_block_plugin_default_directory(void);
guint rr_block_plugin_catalog_rescan(void);
guint rr_block_plugin_catalog_count(void);
GPtrArray *rr_block_plugin_catalog_snapshot(void);

/* Stage a discovered candidate without connecting it to a live graph.
 * Stage is pinned until released; a live graph MUST first drain callbacks,
 * migrate instances and atomically commit its generation. */
typedef struct rr_block_plugin_stage rr_block_plugin_stage_t;
rr_block_plugin_stage_t *rr_block_plugin_stage_open(
   const char *path,const char *expected_provider,char **error_message);
/* Tries newest candidates first, skipping ABI-incompatible versions.
 * Returns a pinned but INACTIVE candidate; does not modify any graph.
 * No automatic fallback to arbitrary directories or unsigned downloads. */
rr_block_plugin_stage_t *rr_block_plugin_stage_best(
   const char *directory,const char *slug,
   const char *expected_provider,char **error_message);
const rr_block_plugin_api_v1_t *rr_block_plugin_stage_api(
   const rr_block_plugin_stage_t *stage);
void rr_block_plugin_stage_close(rr_block_plugin_stage_t *stage);
#endif
