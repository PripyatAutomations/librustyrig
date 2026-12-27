// SPDX-License-Identifier: GPL-2.0-only
/* Test-only replacement DSO: run the actual utility provider through its
 * normal callbacks while counting instance ownership and injecting a late
 * restore failure. Never install this module or scan it for discovery. */
#define rr_block_plugin_entry_v1 rr_test_utility_original_entry_v1
#include "../plugins/utility-dsp.c"
#undef rr_block_plugin_entry_v1

static unsigned created, destroyed, restore_calls, fail_at;
static rr_block_plugin_api_v1_t instrumented;

static void *probe_create(const char *type,
                          const rr_block_plugin_instance_v1_t *config) {
   void *instance = api.create(type, config);
   if (instance) {
      created++;
   }
   return instance;
}

static void probe_destroy(void *instance) {
   if (instance) {
      destroyed++;
      api.destroy(instance);
   }
}

static bool probe_restore(void *instance,
                          const rr_block_plugin_state_v1_t *state) {
   restore_calls++;
   if (fail_at && restore_calls == fail_at) {
      return false;
   }
   return api.load_state(instance, state);
}

RR_PLUGIN_EXPORT void rr_test_utility_probe_counts(unsigned *creates,
                                                  unsigned *destroys) {
   *creates = created;
   *destroys = destroyed;
}

RR_PLUGIN_EXPORT void rr_test_utility_probe_fail_restore(unsigned nth) {
   restore_calls = 0;
   fail_at = nth;
}

RR_PLUGIN_EXPORT const rr_block_plugin_api_v1_t *
rr_block_plugin_entry_v1(uint32_t version) {
   if (version != RR_BLOCK_PLUGIN_ABI_VERSION) {
      return NULL;
   }
   instrumented = api;
   instrumented.create = probe_create;
   instrumented.destroy = probe_destroy;
   instrumented.load_state = probe_restore;
   return &instrumented;
}
