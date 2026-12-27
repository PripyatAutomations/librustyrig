// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/block.plugin.migrate.h>
#include <gmodule.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef void (*probe_counts_fn)(unsigned *, unsigned *);
typedef void (*probe_fail_fn)(unsigned);

static void process_pair(const rr_block_plugin_api_v1_t *old_api, void *original,
                         const rr_block_plugin_api_v1_t *next_api, void *other,
                         const float *in) {
   float before[320], after[320];
   assert(old_api->process(original, in, before, 320, .5f));
   assert(next_api->process(other, in, after, 320, .5f));
   for (size_t k = 0; k < 320; k++) {
      assert(isfinite(before[k]) && isfinite(after[k]));
      assert(before[k] == after[k]);
   }
}

static void assert_counts(probe_counts_fn counts, unsigned want_created,
                          unsigned want_destroyed) {
   unsigned created, destroyed;
   counts(&created, &destroyed);
   assert(created == want_created && destroyed == want_destroyed);
}

int main(int argc, char **argv) {
   assert(argc == 3 && g_module_supported());
   char *error = NULL;
   rr_block_plugin_stage_t *old = rr_block_plugin_stage_open(
      argv[1], "rr-core:utility-dsp", &error);
   assert(old && !error);
   rr_block_plugin_stage_t *next = rr_block_plugin_stage_open(
      argv[2], "rr-core:utility-dsp", &error);
   assert(next && !error);
   GModule *probe = g_module_open(argv[2], G_MODULE_BIND_LOCAL);
   assert(probe);
   probe_counts_fn counts = NULL;
   probe_fail_fn fail_restore = NULL;
   assert(g_module_symbol(probe, "rr_test_utility_probe_counts", (gpointer *)&counts));
   assert(g_module_symbol(probe, "rr_test_utility_probe_fail_restore", (gpointer *)&fail_restore));
   assert(counts && fail_restore);

   const rr_block_plugin_api_v1_t *api = rr_block_plugin_stage_api(old);
   const rr_block_plugin_api_v1_t *next_api = rr_block_plugin_stage_api(next);
   assert(api->class_count == 4 && next_api->class_count == 4);
   const char *ids[] = {"test.beep", "test.speech", "test.squelch", "test.cng"};
   rr_block_plugin_migration_source_t src[4] = {0};
   float in[320], out[320];
   for (size_t k = 0; k < 320; k++) {
      in[k] = .1f * sinf((float)k * .05f);
   }
   for (size_t i = 0; i < 4; i++) {
      src[i].type_id = api->classes[i].type_id;
      src[i].config = (rr_block_plugin_instance_v1_t){ids[i], 16000, 1};
      src[i].old_instance = api->create(src[i].type_id, &src[i].config);
      assert(src[i].old_instance);
      assert(api->process(src[i].old_instance, in, out, 320, .5f));
   }

   rr_block_plugin_migration_t *plan = rr_block_plugin_migration_prepare(
      old, next, src, 4, &error);
   assert(plan && !error && rr_block_plugin_migration_count(plan) == 4);
   assert_counts(counts, 4, 0);
   for (size_t i = 0; i < 4; i++) {
      void *replacement = rr_block_plugin_migration_take(plan, i);
      assert(replacement && replacement != src[i].old_instance);
      assert(!rr_block_plugin_migration_take(plan, i));
      process_pair(api, src[i].old_instance, next_api, replacement, in);
      next_api->destroy(replacement);
   }
   rr_block_plugin_migration_free(plan);
   assert_counts(counts, 4, 4);

   /* Keep all original instances live. A partially staged plan must leave
    * their state unchanged, not merely reject an invalid first class. */
   rr_block_plugin_state_v1_t states[4] = {0};
   for (size_t i = 0; i < 4; i++) {
      states[i].capacity = RR_BLOCK_PLUGIN_MAX_STATE_BYTES;
      states[i].bytes = g_malloc(states[i].capacity);
      assert(api->save_state(src[i].old_instance, &states[i]));
   }
   const char *type = src[1].type_id;
   src[1].type_id = "rr-core:utility/does-not-exist";
   plan = rr_block_plugin_migration_prepare(old, next, src, 4, &error);
   assert(!plan && error && strstr(error, "Block class"));
   g_clear_pointer(&error, g_free);
   src[1].type_id = type;
   assert_counts(counts, 5, 5); /* first replacement created and cleaned */

   /* Now fail the second restore after both replacements were allocated.
    * Both the rejected instance and the earlier staged one must be freed. */
   fail_restore(2);
   plan = rr_block_plugin_migration_prepare(old, next, src, 4, &error);
   assert(!plan && error && strstr(error, "Replacement rejected"));
   g_clear_pointer(&error, g_free);
   assert_counts(counts, 7, 7);
   fail_restore(0);

   for (size_t i = 0; i < 4; i++) {
      rr_block_plugin_state_v1_t after = {
         .bytes = g_malloc(states[i].capacity), .capacity = states[i].capacity
      };
      assert(api->save_state(src[i].old_instance, &after));
      assert(after.format_version == states[i].format_version);
      assert(after.length == states[i].length);
      assert(!memcmp(after.bytes, states[i].bytes, after.length));
      void *reference = api->create(src[i].type_id, &src[i].config);
      assert(reference && api->load_state(reference, &states[i]));
      process_pair(api, src[i].old_instance, api, reference, in);
      api->destroy(reference);
      g_free(after.bytes);
      g_free(states[i].bytes);
   }

   /* Retrying preparation works; cancelling a complete plan releases all
    * untaken replacements without taking ownership of the originals. */
   plan = rr_block_plugin_migration_prepare(old, next, src, 4, &error);
   assert(plan && !error);
   assert_counts(counts, 11, 7);
   rr_block_plugin_migration_free(plan);
   assert_counts(counts, 11, 11);
   for (size_t i = 0; i < 4; i++) {
      assert(api->process(src[i].old_instance, in, out, 320, .5f));
      api->destroy(src[i].old_instance);
   }
   rr_block_plugin_stage_close(next);
   assert(g_module_close(probe));
   rr_block_plugin_stage_close(old);
   puts("PASS: staged replacement, late rollback, original state and retry");
   return 0;
}
