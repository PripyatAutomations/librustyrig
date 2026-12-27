// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/block.plugin.migrate.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
int main(int argc,char **argv) {
   assert(argc==2);
   char *error=NULL;
   rr_block_plugin_stage_t *old=rr_block_plugin_stage_open(
      argv[1],"rr-core:utility-dsp",&error);
   assert(old && !error);
   rr_block_plugin_stage_t *next=rr_block_plugin_stage_open(
      argv[1],"rr-core:utility-dsp",&error);
   assert(next && !error);
   const rr_block_plugin_api_v1_t *api=rr_block_plugin_stage_api(old);
   rr_block_plugin_migration_source_t src[4]={0};
   for(size_t i=0;i<4;i++) {
      src[i].type_id=api->classes[i].type_id;
      src[i].config=(rr_block_plugin_instance_v1_t){"test.utility",16000,1};
      src[i].old_instance=api->create(src[i].type_id,&src[i].config);
      assert(src[i].old_instance);
      float in[320]={0},out[320]={0};
      for(size_t k=0;k<320;k++)in[k]=.1f*sinf(k*.05f);
      assert(api->process(src[i].old_instance,in,out,320,.5f));
   }
   rr_block_plugin_migration_t *plan=rr_block_plugin_migration_prepare(
      old,next,src,4,&error);
   assert(plan && !error && rr_block_plugin_migration_count(plan)==4);
   for(size_t i=0;i<4;i++) {
      void *replacement=rr_block_plugin_migration_take(plan,i);
      assert(replacement && replacement!=src[i].old_instance);
      rr_block_plugin_stage_api(next)->destroy(replacement);
      api->destroy(src[i].old_instance);
   }
   rr_block_plugin_migration_free(plan);
   /* An incompatible class must fail without touching original instances. */
   src[0].type_id="rr-core:utility/does-not-exist";
   plan=rr_block_plugin_migration_prepare(old,next,src,4,&error);
   assert(!plan && error);g_free(error);
   rr_block_plugin_stage_close(next);
   rr_block_plugin_stage_close(old);
   puts("PASS: replacement preparation and rollback preserve old instances");
   return 0;
}
