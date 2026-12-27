// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/block.plugin.discovery.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <glib/gstdio.h>
int main(int argc,char **argv) {
   assert(argc==2);
   const char *dir=argv[1];
   GPtrArray *found=rr_block_plugin_discover(dir,"utility-dsp");
   assert(found && found->len==1);
   rr_block_plugin_candidate_t *c=g_ptr_array_index(found,0);
   assert(c->major==0 && c->minor==1 && c->patch==0);
   assert(g_str_has_suffix(c->path,"rrblock-utility-dsp-0.1.0.so"));
   char *error=NULL;
   rr_block_plugin_stage_t *bad=rr_block_plugin_stage_open(c->path,"wrong-provider",&error);
   assert(!bad && error);g_free(error);
   rr_block_plugin_stage_t *stage=rr_block_plugin_stage_open(c->path,"rr-core:utility-dsp",&error);
   if(!stage) {fprintf(stderr,"stage failed: %s\n",error?error:"unknown");return 1;}
   const rr_block_plugin_api_v1_t *api=rr_block_plugin_stage_api(stage);
   assert(api && api->class_count==4 && api->process);
   rr_block_plugin_instance_v1_t inst={"test.1",16000,1};
   for(guint i=0;i<api->class_count;i++) {
      void *p=api->create(api->classes[i].type_id,&inst);
      assert(p);api->destroy(p);
   }
   rr_block_plugin_stage_close(stage);
   /* A newer filename with stale provider metadata must not displace
    * the real compatible 0.1.0 candidate. */
   char *newer=g_build_filename(dir,"rrblock-utility-dsp-9.0.0.so",NULL);
   char *bytes=NULL;gsize bytes_len=0;
   assert(g_file_get_contents(c->path,&bytes,&bytes_len,NULL));
   assert(g_file_set_contents(newer,bytes,(gssize)bytes_len,NULL));
   g_free(bytes);
   GPtrArray *ranked=rr_block_plugin_discover(dir,"utility-dsp");
   assert(ranked->len==2);
   assert(((rr_block_plugin_candidate_t *)g_ptr_array_index(ranked,0))->major==9);
   g_ptr_array_unref(ranked);
   rr_block_plugin_stage_t *best=rr_block_plugin_stage_best(
      dir,"utility-dsp","rr-core:utility-dsp",&error);
   assert(best && !error);
   assert(rr_block_plugin_stage_api(best)->class_count==4);
   rr_block_plugin_stage_close(best);
   /* Scanning native plug-ins must be read-only and available without
    * loading anything into the running graph. */
   GPtrArray *inventory=rr_block_plugin_discover_all(dir);
   assert(inventory && inventory->len==2);
   const rr_block_plugin_inventory_item_t *item=g_ptr_array_index(inventory,0);
   assert(item && !strcmp(item->slug,"utility-dsp") && item->major==9);
   g_ptr_array_unref(inventory);
   assert(g_setenv("RR_BLOCK_PLUGIN_DIR",dir,TRUE));
   assert(rr_block_plugin_catalog_rescan()==2);
   assert(rr_block_plugin_catalog_count()==2);
   GPtrArray *snapshot=rr_block_plugin_catalog_snapshot();
   assert(snapshot && snapshot->len==2);
   g_ptr_array_unref(snapshot);
   assert(g_unlink(newer)==0);
   assert(rr_block_plugin_catalog_rescan()==1);
   g_unsetenv("RR_BLOCK_PLUGIN_DIR");
   g_free(newer);
   g_ptr_array_unref(found);
   found=rr_block_plugin_discover(dir,"../bad");
   assert(found && !found->len);
   g_ptr_array_unref(found);
   puts("PASS: versioned discovery and staged ABI validation");
   return 0;
}
