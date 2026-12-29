// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_BLOCK_PLUGIN_H
#define LIBRUSTYRIG_BLOCK_PLUGIN_H
/* Routing processor provider ABI v1: independent of GTK and fwdsp.
 * Host owns graph node identity, wires, subscriptions and permissions.
 * Provider owns implementation and per-instance DSP state.
 *
 * Hot replacement MUST stage and validate the new provider first, then
 * suspend affected instances at a frame boundary, drain all process()
 * callbacks, save state, restore replacement instances and publish them
 * atomically. On failure retain the old provider. Never dlclose while a
 * callback, script event or property resolver references its code.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define RR_BLOCK_PLUGIN_ABI_VERSION 1u
#define RR_BLOCK_PLUGIN_MAX_STATE_BYTES (256u * 1024u)
#define RR_BLOCK_PLUGIN_MAX_PROCESS_FRAMES 960u
/* This legacy public include and rrpb/block.runtime.h describe the same ABI.
 * Use a shared definition guard so either header may be included first. */
#ifndef RR_BLOCK_PLUGIN_ABI_V1_TYPES_DEFINED
#define RR_BLOCK_PLUGIN_ABI_V1_TYPES_DEFINED 1
typedef enum {
   RR_BLOCK_PLUGIN_PCM_F32=1,
   RR_BLOCK_PLUGIN_NUMBER=2,
   RR_BLOCK_PLUGIN_BOOLEAN=3
} rr_block_plugin_signal_t;
typedef struct {
   const char *id; /* Stable port symbol, never GTK label or array index. */
   rr_block_plugin_signal_t signal;
   bool output;
   uint32_t channels;
} rr_block_plugin_port_v1_t;
typedef struct {
   const char *type_id; /* Stable ID, e.g. rr-core:dsp/beep-buster */
   const char *label;
   const rr_block_plugin_port_v1_t *ports;
   uint32_t port_count;
   uint32_t rate_min, rate_max;
} rr_block_plugin_class_v1_t;
typedef struct {
   const char *instance_id; /* Borrowed graph owner identity. */
   uint32_t rate, channels;
} rr_block_plugin_instance_v1_t;
typedef struct {
   uint32_t format_version, length, capacity;
   uint8_t *bytes; /* Host-owned, bounded, off the PCM thread. */
} rr_block_plugin_state_v1_t;
typedef struct {
   uint32_t abi_version, struct_size;
   const char *provider_id, *provider_version;
   const rr_block_plugin_class_v1_t *classes;
   uint32_t class_count;
   void *(*create)(const char *type_id,
                   const rr_block_plugin_instance_v1_t *instance);
   /* Real-time safe: no blocking, allocation or graph mutation. */
   bool (*process)(void *instance, const float *in, float *out,
                   size_t frames, float control);
   /* Normal graph property writes occur on the owner/control thread,
    * never concurrently with process(); the host serializes commits. */
   bool (*set_number)(void *instance, const char *property, double value);
   bool (*get_number)(const void *instance, const char *property, double *value);
   bool (*save_state)(const void *instance, rr_block_plugin_state_v1_t *state);
   bool (*load_state)(void *instance, const rr_block_plugin_state_v1_t *state);
   void (*destroy)(void *instance);
   bool (*can_unload)(void);
   void (*shutdown)(void);
} rr_block_plugin_api_v1_t;
/* dlsym or GModule symbol: rr_block_plugin_entry_v1.
 * Validate ABI, callback table, type/port identities and version before use. */
typedef const rr_block_plugin_api_v1_t *
   (*rr_block_plugin_entry_v1_fn)(uint32_t requested_abi);
#endif /* RR_BLOCK_PLUGIN_ABI_V1_TYPES_DEFINED */
#endif
