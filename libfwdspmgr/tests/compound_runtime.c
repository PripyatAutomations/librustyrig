// SPDX-License-Identifier: GPL-2.0-only
/* Headless IC worker adapter tests with mocked supervisor: no worker spawned. */
#include <assert.h>
#include <string.h>
#include <glib.h>
#include <libfwdspmgr/compound.runtime.h>

static bool active, online;
static char worker[64], command[1024], element_name[64], property_name[64];
static double property_value;
static unsigned starts,stops,writes,sets;
static void output(const char *name,const void *samples,size_t size,void *user) {
   (void)name; (void)samples; (void)size; (void)user;
}
bool fwdsp_audio_native_processor_start(const char *name,const char *pipeline,
   fwdsp_processor_output_cb callback,void *data) {
   (void)data;
   assert(callback==output && !active);
   g_strlcpy(worker,name,sizeof(worker));
   g_strlcpy(command,pipeline,sizeof(command));
   active=true;starts++;
   return true;
}
bool fwdsp_audio_native_processor_ready(const char *name) {
   return active && online && !strcmp(name,worker);
}
bool fwdsp_processor_write(const char *name,const void *samples,size_t length) {
   if(!active || strcmp(name,worker) || !samples || !length) return false;
   writes++;return true;
}
bool fwdsp_processor_set_property(const char *name,const char *element,
                                  const char *property,double value) {
   if(!active || strcmp(name,worker)) return false;
   g_strlcpy(element_name,element,sizeof(element_name));
   g_strlcpy(property_name,property,sizeof(property_name));
   property_value=value;sets++;
   return true;
}
bool fwdsp_processor_stop(const char *name) {
   if(!active || strcmp(name,worker)) return false;
   active=false;online=false;stops++;return true;
}
int main(void) {
   char error[256]={0};
   rr_compound_catalog_t *cat=rr_compound_catalog_new();
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(cat && g && rr_compound_graph_set_page_type(g,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(g,"fx","lv2:calf-compressor","lv2"));
   assert(rr_compound_graph_add_port(g,"fx","sink",3,48000,false,false));
   assert(rr_compound_graph_add_port(g,"fx","src",3,48000,true,false));
   assert(rr_compound_graph_expose(g,cat,"IN",false,"fx","sink"));
   assert(rr_compound_graph_expose(g,cat,"OUT",true,"fx","src"));
   assert(rr_compound_graph_expose_property(g,"THRESHOLD","fx","threshold"));
   assert(rr_compound_catalog_publish(cat,"user.comp",1,g,error,sizeof(error)));

   rr_compound_fwdsp_instance_t instance={0};
   assert(!rr_compound_fwdsp_start(&instance,cat,"user.comp","sink.bad",
      output,NULL,error,sizeof(error)));
   assert(!rr_compound_fwdsp_start(&instance,cat,"user.comp","proc.bad/name",
      output,NULL,error,sizeof(error)));
   assert(rr_compound_fwdsp_start(&instance,cat,"user.comp","proc.ic_001",
      output,NULL,error,sizeof(error)));
   assert(starts==1 && instance.pcm_rate_hz==48000);
   assert(strstr(command,"calf-compressor name=fx"));
   assert(!rr_compound_fwdsp_ready(&instance));
   short samples[16]={0};
   assert(!rr_compound_fwdsp_write(&instance,samples,sizeof(samples)));
   assert(!rr_compound_fwdsp_set_property(&instance,cat,"THRESHOLD",-12.));
   online=true;
   assert(rr_compound_fwdsp_ready(&instance));
   assert(rr_compound_fwdsp_write(&instance,samples,sizeof(samples)));
   assert(writes==1);
   assert(!rr_compound_fwdsp_set_property(&instance,cat,"HIDDEN",4.));
   assert(rr_compound_fwdsp_set_property(&instance,cat,"THRESHOLD",-12.));
   assert(sets==1 && !strcmp(element_name,"fx") &&
          !strcmp(property_name,"threshold") && property_value==-12.);
   /* Changing a shared definition requires a new authorized worker
    * generation. Never route new aliases into the old running instance. */
   rr_compound_graph_t *next=rr_compound_graph_clone(
      rr_compound_catalog_graph(cat,"user.comp"));
   assert(next && rr_compound_catalog_publish(cat,"user.comp",2,
      next,error,sizeof(error)));
   assert(!rr_compound_fwdsp_set_property(&instance,cat,"THRESHOLD",-6.));
   assert(sets==1);
   assert(!rr_compound_fwdsp_start(&instance,cat,"user.comp","proc.ic_001",
      output,NULL,error,sizeof(error)));
   assert(rr_compound_fwdsp_stop(&instance));
   assert(stops==1 && !instance.started);
   assert(!rr_compound_fwdsp_stop(&instance));

   rr_compound_catalog_free(cat);
   g_print("compound fwdsp runtime bridge: PASS\n");
   return 0;
}
