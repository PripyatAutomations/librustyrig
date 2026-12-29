// SPDX-License-Identifier: GPL-2.0-only
/* Native LV2 page recipe tests. Pure graph compilation; no Lilv needed. */
#include <assert.h>
#include <string.h>
#include <glib.h>
#include <librustyrig/compound.graph.h>
#include <libfwdspmgr/lv2.recipe.h>

static rr_compound_graph_t *one(const rr_compound_catalog_t *cat,
                                unsigned rate,const char *uri) {
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(g && rr_compound_graph_set_page_type(g,RR_COMPOUND_PAGE_LV2));
   assert(rr_compound_graph_add_native(g,"filter",uri,"lv2"));
   assert(rr_compound_graph_add_port(g,"filter","sink",3,rate,false,false));
   assert(rr_compound_graph_add_port(g,"filter","src",3,rate,true,false));
   assert(rr_compound_graph_expose(g,cat,"IN",false,"filter","sink"));
   assert(rr_compound_graph_expose(g,cat,"OUT",true,"filter","src"));
   return g;
}
int main(void) {
   char error[192]={0};
   rr_compound_catalog_t *cat=rr_compound_catalog_new();
   assert(cat);
   assert(rr_compound_catalog_publish(cat,"native.test",1,
      one(cat,44100,"lv2:http://example.org/plugin#amp"),
      error,sizeof(error)));
   unsigned rate=0;
   char *recipe=rr_pipeline_compound_lv2_compile(cat,"native.test",
                                                 &rate,error,sizeof(error));
   assert(recipe && rate==44100 &&
      g_str_has_prefix(recipe,"lv2v1|44100|filter|") &&
      strstr(recipe,"%3A") && strstr(recipe,"%23"));
   g_free(recipe);

   assert(rr_compound_catalog_publish(cat,"native.unclocked",1,
      one(cat,0,"lv2:http://example.org/plugin#amp"),
      error,sizeof(error)));
   assert(!rr_pipeline_compound_lv2_compile(cat,"native.unclocked",
                                            &rate,error,sizeof(error)));
   assert(strstr(error,"unresolved/unsupported"));

   assert(rr_compound_catalog_publish(cat,"native.factory",1,
      one(cat,48000,"lv2:calf-compressor"),
      error,sizeof(error)));
   assert(!rr_pipeline_compound_lv2_compile(cat,"native.factory",
                                            &rate,error,sizeof(error)));
   assert(strstr(error,"canonical plugin URI"));

   rr_compound_catalog_free(cat);
   g_print("native LV2 recipe: PASS\n");
   return 0;
}
