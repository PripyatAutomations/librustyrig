// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/block.plugin.h>
#include <gmodule.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
int main(int argc,char **argv) {
   assert(argc==2 && g_module_supported());
   GModule *m=g_module_open(argv[1],G_MODULE_BIND_LOCAL);
   if(!m) { fprintf(stderr,"%s\n",g_module_error()); return 1; }
   rr_block_plugin_entry_v1_fn entry=NULL;
   assert(g_module_symbol(m,"rr_block_plugin_entry_v1",(gpointer*)&entry));
   assert(entry && entry(99)==NULL);
   const rr_block_plugin_api_v1_t *api=entry(RR_BLOCK_PLUGIN_ABI_VERSION);
   assert(api && api->abi_version==1 && api->struct_size==sizeof(*api));
   assert(api->class_count==4 && api->create && api->process &&
          api->save_state && api->load_state && api->destroy);
   for(uint32_t i=0;i<api->class_count;i++) {
      const rr_block_plugin_class_v1_t *klass=&api->classes[i];
      rr_block_plugin_instance_v1_t spec={"test.utility.1",16000,1};
      void *old=api->create(klass->type_id,&spec);
      void *fresh=api->create(klass->type_id,&spec);
      assert(old && fresh);
      float in[320]={0},out[320]={0};
      for(size_t k=0;k<320;k++) in[k]=.1f*sinf((float)k*.05f);
      assert(api->process(old,in,out,320,.5f));
      for(size_t k=0;k<320;k++) assert(isfinite(out[k]));
      uint8_t buf[RR_BLOCK_PLUGIN_MAX_STATE_BYTES];
      rr_block_plugin_state_v1_t state={.bytes=buf,.capacity=sizeof(buf)};
      assert(api->save_state(old,&state));
      assert(state.format_version && state.length && state.length<=sizeof(buf));
      assert(api->load_state(fresh,&state));
      assert(api->process(fresh,in,out,320,.5f));
      for(size_t k=0;k<320;k++) assert(isfinite(out[k]));
      api->destroy(old);api->destroy(fresh);
   }
   /* New Beep Buster must genuinely process both native HQ clocks,
    * while retaining the 320-frame plugin ABI and public telemetry. */
   const char *notch_type=api->classes[0].type_id;
   assert(api->classes[0].rate_min==16000 &&
          api->classes[0].rate_max==48000);
   for(unsigned i=0;i<2;i++) {
      const unsigned rate=i ? 48000u : 44100u;
      rr_block_plugin_instance_v1_t spec={"test.beep.hq",rate,1};
      void *notch=api->create(notch_type,&spec);
      assert(notch);
      assert(api->set_number(notch,"reduction_db",60.));
      assert(api->set_number(notch,"carrier_detect_ms",120.));
      assert(api->set_number(notch,"cw_enabled",1.));
      assert(api->set_number(notch,"carrier_enabled",1.));
      assert(api->set_number(notch,"max_cw",4.));
      assert(api->set_number(notch,"max_carriers",2.));
      assert(api->set_number(notch,"cw_tail_ms",8000.));
      assert(api->set_number(notch,"carrier_tail_ms",45000.));
      assert(api->set_number(notch,"cw_detect_ms",60.));
      double count=0.,hz=0.,track=0.;
      float in[320],out[320];
      for(unsigned block=0;block<rate*2/320;block++) {
         for(unsigned k=0;k<320;k++) {
            const double t=(double)(block*320u+k)/rate;
            in[k]=.22f*sinf((float)(6.283185307179586*1000.*t));
         }
         assert(api->process(notch,in,out,320,0.f));
         for(unsigned k=0;k<320;k++)assert(isfinite(out[k]));
      }
      assert(api->get_number(notch,"notch_count",&count));
      assert(api->get_number(notch,"notch_hz",&hz));
      assert(api->get_number(notch,"track.0.hold_frames",&track));
      assert(count>0. && fabs(hz-1000.)<40.);
      assert(track>=0.);
      api->destroy(notch);
   }
   assert(g_module_close(m));
   puts("PASS: four utility providers load, process and restore state");
   return 0;
}
