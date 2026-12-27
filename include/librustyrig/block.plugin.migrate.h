// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_BLOCK_PLUGIN_MIGRATE_H
#define LIBRUSTYRIG_BLOCK_PLUGIN_MIGRATE_H
#include <librustyrig/block.plugin.discovery.h>
/* PREPARATION ONLY. The caller still owns and runs old instances.
 * The graph owner must quiesce/drain process callbacks and atomically swap
 * prepared instance pointers at a frame boundary before taking ownership.
 * Neither this API nor discovery replaces running graph code by itself. */
typedef struct {
   const char *type_id;
   rr_block_plugin_instance_v1_t config;
   void *old_instance;
} rr_block_plugin_migration_source_t;
typedef struct rr_block_plugin_migration rr_block_plugin_migration_t;
rr_block_plugin_migration_t *rr_block_plugin_migration_prepare(
   const rr_block_plugin_stage_t *old_provider,
   const rr_block_plugin_stage_t *replacement,
   const rr_block_plugin_migration_source_t *sources,
   size_t count,char **error_message);
size_t rr_block_plugin_migration_count(const rr_block_plugin_migration_t *plan);
/* Transfer one prepared instance ONLY after a graph-owner swap succeeds.
 * Once taken, the replacement provider's destroy() owns its lifetime. */
void *rr_block_plugin_migration_take(rr_block_plugin_migration_t *plan,size_t index);
/* Rollback any untaken instances. Never unload either provider here. */
void rr_block_plugin_migration_free(rr_block_plugin_migration_t *plan);
#endif
