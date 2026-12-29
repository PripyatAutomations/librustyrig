// SPDX-License-Identifier: GPL-2.0-only
/* Pure Gst/LV2 worker recipe smoke tests. No GStreamer or workers launched. */
#include <assert.h>
#include <string.h>
#include <glib.h>
#include <librustyrig/compound.graph.h>
#include <libfwdspmgr/compound.recipe.h>

static rr_compound_graph_t *chain(const rr_compound_catalog_t *cat,
                                 rr_compound_page_type_t domain,
                                 const char *effect) {
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(g && rr_compound_graph_set_page_type(g,domain));
   if(domain==RR_COMPOUND_PAGE_GSTREAMER) {
      assert(rr_compound_graph_add_native(g,"first","gst:audioconvert","gst"));
      assert(rr_compound_graph_add_port(g,"first","sink",3,48000,false,false));
      assert(rr_compound_graph_add_port(g,"first","src",3,48000,true,false));
   }
   assert(rr_compound_graph_add_native(g,"effect",effect,"lv2"));
   assert(rr_compound_graph_add_port(g,"effect","sink",3,48000,false,false));
   assert(rr_compound_graph_add_port(g,"effect","src",3,48000,true,false));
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
      chain(cat,RR_COMPOUND_PAGE_GSTREAMER,"lv2:calf-compressor"),
      error,sizeof(error)));
   unsigned rate=0;
   char *launch=rr_pipeline_compound_gst_compile(cat,"mixed",
      &rate,error,sizeof(error));
   assert(launch && rate==48000);
   assert(strstr(launch,"audioconvert name=first ! calf-compressor name=effect"));
   assert(strstr(launch,"processor-src") && strstr(launch,"processor-sink"));
   g_free(launch);

   assert(rr_compound_catalog_publish(cat,"legacy",1,
      chain(cat,RR_COMPOUND_PAGE_LV2,"lv2:calf-compressor"),
      error,sizeof(error)));
   launch=rr_pipeline_compound_gst_compile(cat,"legacy",
      &rate,error,sizeof(error));
   assert(launch && rate==48000 &&
      strstr(launch,"calf-compressor name=effect"));
   g_free(launch);

   assert(rr_compound_catalog_publish(cat,"unresolved",1,
      chain(cat,RR_COMPOUND_PAGE_LV2,"urn:example:effect"),
      error,sizeof(error)));
   assert(!rr_pipeline_compound_gst_compile(cat,"unresolved",
      &rate,error,sizeof(error)));
   assert(!rr_pipeline_compound_gst_compile(cat,"absent",
      &rate,error,sizeof(error)));

   rr_compound_catalog_free(cat);
   g_print("compound Gst/LV2 worker recipe: PASS\n");
   return 0;
}
