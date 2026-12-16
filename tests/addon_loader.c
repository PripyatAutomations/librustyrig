// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/addon.h>
#include <glib.h>
#include <assert.h>
#include <string.h>
int main(int argc,char **argv) {
   assert(argc==2);
   char *error=NULL;
   assert(!rr_addon_type_find("org.example:test/processor"));
   rr_addon_t *loaded=rr_addon_load(argv[1],&error);
   assert(loaded && !error);
   const rr_block_descriptor_t *type=rr_addon_type_find("org.example:test/processor");
   assert(type && type->category==RR_BLOCK_DSP);
   assert(!strcmp(type->label,"Test processor"));
   rr_block_property_binding_t binding={0};
   assert(rr_block_property_access_begin("addon.sample",&binding));
   rr_property_snapshot_t snap={0};
   assert(binding.provider->read(binding.owner,"addon.sample","enabled",&snap));
   assert(snap.value_type==VAL_BOOL && snap.value.i==1);
   rr_block_property_access_end();
   assert(!rr_addon_unload(loaded)); /* pinned, not an unsafe dlclose */
   assert(rr_addon_type_find("org.example:test/processor")==type);
   assert(!rr_addon_load(argv[1],&error));
   assert(error && strstr(error,"Duplicate"));
   g_free(error);
   return 0;
}
