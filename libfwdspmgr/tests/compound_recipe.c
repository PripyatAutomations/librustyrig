// SPDX-License-Identifier: GPL-2.0-only
/* Pure Gst/LV2 worker recipe smoke tests. No GStreamer or workers launched. */
#include <assert.h>
#include <string.h>
#include <glib.h>
#include <librustyrig/compound.graph.h>
#include <libfwdspmgr/compound.recipe.h>

static rr_compound_graph_t *chain(const rr_compound_catalog_t *cat,
                                 rr_compound_page_type_t domain,
                                 const char *effect,unsigned sample_rate) {
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(g && rr_compound_graph_set_page_type(g,domain));
   if(domain==RR_COMPOUND_PAGE_GSTREAMER) {
      assert(rr_compound_graph_add_native(g,"first","gst:audioconvert","gst"));
      assert(rr_compound_graph_add_port(g,"first","sink",3,sample_rate,false,false));
      assert(rr_compound_graph_add_port(g,"first","src",3,sample_rate,true,false));
   }
   assert(rr_compound_graph_add_native(g,"effect",effect,"lv2"));
   assert(rr_compound_graph_add_port(g,"effect","sink",3,sample_rate,false,false));
   assert(rr_compound_graph_add_port(g,"effect","src",3,sample_rate,true,false));
   if(domain==RR_COMPOUND_PAGE_GSTREAMER)
      assert(rr_compound_graph_connect(g,cat,"first","src","effect","sink"));
   assert(rr_compound_graph_expose(g,cat,"IN",false,
      domain==RR_COMPOUND_PAGE_GSTREAMER?"first":"effect","sink"));
   assert(rr_compound_graph_expose(g,cat,"OUT",true,"effect","src"));
   return g;
}

int main(void) {
   char error[256]={0};
   rr_compound_catalog_t *cat=rr_compound_catalog_new();
   assert(cat);
   assert(rr_compound_catalog_publish(cat,"mixed",1,
      chain(cat,RR_COMPOUND_PAGE_GSTREAMER,"lv2:calf-compressor",48000),
      error,sizeof(error)));
   unsigned rate=0;
   char *launch=rr_pipeline_compound_gst_compile(cat,"mixed",
      &rate,error,sizeof(error));
   assert(launch && rate==48000);
   assert(strstr(launch,"audioconvert name=first ! calf-compressor name=effect"));
   assert(strstr(launch,"processor-src") && strstr(launch,"processor-sink"));
   g_free(launch);

   assert(rr_compound_catalog_publish(cat,"legacy",1,
      chain(cat,RR_COMPOUND_PAGE_LV2,"lv2:calf-compressor",48000),
      error,sizeof(error)));
   /* Native LV2 definitions must never be reinterpreted as Gst chains. */
   launch=rr_pipeline_compound_gst_compile(cat,"legacy",
      &rate,error,sizeof(error));
   assert(!launch);

   assert(rr_compound_catalog_publish(cat,"unresolved",1,
      chain(cat,RR_COMPOUND_PAGE_LV2,"urn:example:effect",48000),
      error,sizeof(error)));
   assert(!rr_pipeline_compound_gst_compile(cat,"unresolved",
      &rate,error,sizeof(error)));
   assert(!rr_pipeline_compound_gst_compile(cat,"absent",
      &rate,error,sizeof(error)));

   /* An all-AUTO GStreamer definition cannot launch without an
    * explicitly negotiated clock. Native LV2 pages are *never* passed
    * to this GStreamer compiler, regardless of their clock. */
   assert(rr_compound_catalog_publish(cat,"unclocked",1,
      chain(cat,RR_COMPOUND_PAGE_GSTREAMER,"lv2:calf-compressor",0),
      error,sizeof(error)));
   assert(!rr_pipeline_compound_gst_compile(cat,"unclocked",
      &rate,error,sizeof(error)));
   assert(strstr(error,"unresolved or unsupported IC PCM clock"));

   /* A legal graph may have an explicit rate transition at its ports, but
    * the conservative linear worker recipe cannot silently convert clocks. */
   rr_compound_graph_t *clock=rr_compound_graph_new();
   assert(clock && rr_compound_graph_set_page_type(clock,
      RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(clock,"first","gst:audioconvert","gst"));
   assert(rr_compound_graph_add_native(clock,"last","lv2:calf-compressor","lv2"));
   assert(rr_compound_graph_add_port(clock,"first","sink",3,48000,false,false));
   assert(rr_compound_graph_add_port(clock,"first","src",3,44100,true,false));
   assert(rr_compound_graph_add_port(clock,"last","sink",3,44100,false,false));
   assert(rr_compound_graph_add_port(clock,"last","src",3,48000,true,false));
   assert(rr_compound_graph_connect(clock,cat,"first","src","last","sink"));
   assert(rr_compound_graph_expose(clock,cat,"IN",false,"first","sink"));
   assert(rr_compound_graph_expose(clock,cat,"OUT",true,"last","src"));
   assert(rr_compound_catalog_publish(cat,"clock-mismatch",1,clock,
      error,sizeof(error)));
   assert(!rr_pipeline_compound_gst_compile(cat,"clock-mismatch",
      &rate,error,sizeof(error)));
   assert(strstr(error,"incompatible or undeclared PCM link"));

   rr_compound_catalog_free(cat);
   g_print("compound Gst/LV2 worker recipe: PASS\n");
   return 0;
}
