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
   rr_block_plugin_stage_t *best=rr_block_plugin_stage_best(
      dir,"utility-dsp","rr-core:utility-dsp",&error);
   assert(best && !error);
   assert(rr_block_plugin_stage_api(best)->class_count==4);
   rr_block_plugin_stage_close(best);
   g_ptr_array_unref(found);
   found=rr_block_plugin_discover(dir,"../bad");
   assert(found && !found->len);
   g_ptr_array_unref(found);
   puts("PASS: versioned discovery and staged ABI validation");
   return 0;
}
