// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_ADDON_H
#define LIBRUSTYRIG_ADDON_H
#include <stdint.h>
#include <stdbool.h>
#include <librustyrig/block.registry.h>
#ifdef __cplusplus
extern "C" {
#endif
#define RR_ADDON_ABI_MAJOR 1u
typedef struct rr_addon rr_addon_t;
/* Stable entrypoint: rr_addon_init_v1. The host does not transfer ownership
 * of the API or context. Plugin-owned callbacks remain valid while pinned. */
typedef struct {
   uint32_t struct_size;
   uint32_t abi_major;
   uint32_t abi_minor;
   void *context;
   bool (*register_properties)(void *context,
       rr_block_property_resolver_fn resolver, void *userdata);
   bool (*register_type)(void *context, const rr_block_descriptor_t *descriptor);
} rr_addon_host_v1_t;
typedef bool (*rr_addon_init_v1_fn)(const rr_addon_host_v1_t *host);
/* Explicit local path only. No module is ever loaded because a graph
 * snapshot names it. Successful modules are pinned for the process lifetime,
 * avoiding use-after-dlclose from borrowed property provider callbacks. */
rr_addon_t *rr_addon_load(const char *absolute_path, char **error_message);
const rr_block_descriptor_t *rr_addon_type_find(const char *plugin_id);
/* Runtime unloading is deliberately unsupported until all dispatch paths
 * use owning leases instead of borrowed property bindings. */
bool rr_addon_unload(rr_addon_t *addon);
#ifdef __cplusplus
}
#endif
#endif
