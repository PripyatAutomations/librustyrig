// SPDX-License-Identifier: GPL-2.0-only
/* Native LV2 page recipe tests. Pure graph compilation; no Lilv needed. */
#include <assert.h>
#include <string.h>
#include <glib.h>
#include <librustyrig/compound.graph.h>
#include <librustyscript/signal.gate.h>
#include <libfwdspmgr/lv2.recipe.h>

static rr_compound_graph_t *one(const rr_compound_catalog_t *cat,
                                unsigned rate,const char *uri) {
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(g && rr_compound_graph_set_page_type(g,RR_COMPOUND_PAGE_LV2));
   assert(rr_compound_graph_add_native(g,"filter",uri,"lv2"));
   assert(rr_compound_graph_add_port(g,"filter","sink",3,rate,false,false));
   assert(rr_compound_graph_add_port(g,"filter","src",3,rate,true,false));
   assert(rr_compound_graph_add_port(g,"filter","cv:cutoff",
                                    RR_SIGNAL_NUMBER,0,false,false));
   assert(rr_compound_graph_add_port(g,"filter","midi:input",
                                    RR_SIGNAL_MIDI,0,false,false));
   assert(rr_compound_graph_expose(g,cat,"IN",false,"filter","sink"));
   assert(rr_compound_graph_expose(g,cat,"OUT",true,"filter","src"));
   assert(rr_compound_graph_expose(g,cat,"CUTOFF",false,"filter","cv:cutoff"));
   assert(rr_compound_graph_expose(g,cat,"NOTES",false,"filter","midi:input"));
   return g;
}
/* Build effects out of signal order: the executable must follow cables,
 * never insertion order or alphanumeric block IDs. */
static rr_compound_graph_t *serial(const rr_compound_catalog_t *cat,
                                   unsigned rate) {
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(g && rr_compound_graph_set_page_type(g,RR_COMPOUND_PAGE_LV2));
   const char *ids[]={"compress","input_eq","limiter"};
   const char *uris[]={"lv2:urn:rustyrig:test:compress",
                       "lv2:urn:rustyrig:test:eq",
                       "lv2:urn:rustyrig:test:limit"};
   for(unsigned i=0;i<3;i++) {
      assert(rr_compound_graph_add_native(g,ids[i],uris[i],"lv2"));
      assert(rr_compound_graph_add_port(g,ids[i],"sink",3,rate,false,false));
      assert(rr_compound_graph_add_port(g,ids[i],"src",3,rate,true,false));
   }
   assert(rr_compound_graph_connect(g,cat,"input_eq","src","compress","sink"));
   assert(rr_compound_graph_connect(g,cat,"compress","src","limiter","sink"));
   assert(rr_compound_graph_expose(g,cat,"IN",false,"input_eq","sink"));
   assert(rr_compound_graph_expose(g,cat,"OUT",true,"limiter","src"));
   return g;
}
static rr_compound_graph_t *branches(const rr_compound_catalog_t *cat,
                                     bool mix) {
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(g && rr_compound_graph_set_page_type(g,RR_COMPOUND_PAGE_LV2));
   const char *ids[]={"join","split","side"};
   for(unsigned i=0;i<3;i++) {
      assert(rr_compound_graph_add_native(g,ids[i],
         "lv2:urn:rustyrig:test:gain","lv2"));
      assert(rr_compound_graph_add_port(g,ids[i],"sink",3,48000,false,
         mix && i==0));
      assert(rr_compound_graph_add_port(g,ids[i],"src",3,48000,true,false));
   }
   assert(rr_compound_graph_connect(g,cat,"split","src","side","sink"));
   assert(rr_compound_graph_connect(g,cat,"split","src","join","sink"));
   if(mix) {
      assert(rr_compound_graph_connect(g,cat,"side","src","join","sink"));
      /* A live two-source join cannot turn mixing off without first
       * disconnecting one producer. Existing cables are preserved. */
      assert(!rr_compound_graph_set_input_mix(g,"join","sink",false));
      assert(rr_compound_graph_set_input_mix(g,"join","sink",true));
   }
   assert(rr_compound_graph_expose(g,cat,"IN",false,"split","sink"));
   assert(rr_compound_graph_expose(g,cat,"OUT",true,"join","src"));
   return g;
}
/* Same two effects have three independent private connections:
 * PCM, CV, and MIDI. None of them is a public wire without INSIDE binding. */
static rr_compound_graph_t *mixed(const rr_compound_catalog_t *cat) {
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(g && rr_compound_graph_set_page_type(g,RR_COMPOUND_PAGE_LV2));
   for(unsigned i=0;i<2;i++) {
      const char *id=i?"second":"first";
      assert(rr_compound_graph_add_native(g,id,
         "lv2:urn:rustyrig:lv2:test","lv2"));
      assert(rr_compound_graph_add_port(g,id,"sink",3,48000,false,false));
      assert(rr_compound_graph_add_port(g,id,"src",3,48000,true,false));
      assert(rr_compound_graph_add_port(g,id,"cv:gain",RR_SIGNAL_NUMBER,
                                       0,false,false));
      if(i)assert(rr_compound_graph_add_port(g,id,"midi:input",RR_SIGNAL_MIDI,
                                             0,false,false));
   }
   assert(rr_compound_graph_add_port(g,"first","cv:envelope",
                                    RR_SIGNAL_NUMBER,0,true,false));
   assert(rr_compound_graph_add_port(g,"first","midi:output",
                                    RR_SIGNAL_MIDI,0,true,false));
   assert(rr_compound_graph_connect(g,cat,"first","src","second","sink"));
   assert(rr_compound_graph_connect(g,cat,
      "first","cv:envelope","second","cv:gain"));
   assert(rr_compound_graph_connect(g,cat,"first","midi:output","second","midi:input"));
   assert(rr_compound_graph_expose(g,cat,"IN",false,"first","sink"));
   assert(rr_compound_graph_expose(g,cat,"OUT",true,"second","src"));
   assert(rr_compound_graph_expose(g,cat,"ENVELOPE",true,
                                   "first","cv:envelope"));
   return g;
}
/* No dummy audio source: a MIDI instrument drives PCM output using
 * its negotiated clock, and the only public input is a typed event pin. */
static rr_compound_graph_t *instrument(const rr_compound_catalog_t *cat) {
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(g && rr_compound_graph_set_page_type(g,RR_COMPOUND_PAGE_LV2));
   assert(rr_compound_graph_add_native(g,"synth",
      "lv2:urn:rustyrig:test:synth","lv2"));
   assert(rr_compound_graph_add_port(g,"synth","src",3,48000,true,false));
   assert(rr_compound_graph_add_port(g,"synth","midi:input",
                                    RR_SIGNAL_MIDI,0,false,false));
   assert(rr_compound_graph_expose(g,cat,"NOTES",false,"synth","midi:input"));
   assert(rr_compound_graph_expose(g,cat,"AUDIO",true,"synth","src"));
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
      g_str_has_prefix(recipe,"lv2v4|44100|1|0|0|0|0|filter|") &&
      strstr(recipe,"%3A") && strstr(recipe,"%23"));
   g_free(recipe);

   assert(rr_compound_catalog_publish(cat,"native.chain",1,
      serial(cat,48000),error,sizeof(error)));
   recipe=rr_pipeline_compound_lv2_compile(cat,"native.chain",
                                           &rate,error,sizeof(error));
   assert(recipe && rate==48000 &&
      g_str_has_prefix(recipe,"lv2v4|48000|3|2|0|2|0|input_eq|"));
   const char *first=strstr(recipe,"|input_eq|");
   const char *second=strstr(recipe,"|compress|");
   const char *third=strstr(recipe,"|limiter|");
   assert(first && second && third && first<second && second<third);
   g_free(recipe);

   assert(rr_compound_catalog_publish(cat,"native.branch",1,
      branches(cat,true),error,sizeof(error)));
   recipe=rr_pipeline_compound_lv2_compile(cat,"native.branch",
                                            &rate,error,sizeof(error));
   assert(recipe && g_str_has_prefix(recipe,"lv2v4|48000|3|3|0|2|0|"));
   assert(strstr(recipe,"|split|") && strstr(recipe,"|side|") &&
          strstr(recipe,"|join|"));
   g_free(recipe);
   assert(rr_compound_catalog_publish(cat,"native.branch.unjoined",1,
      branches(cat,false),error,sizeof(error)));
   assert(!rr_pipeline_compound_lv2_compile(cat,"native.branch.unjoined",
                                            &rate,error,sizeof(error)));
   assert(strstr(error,"invalid graph"));

   assert(rr_compound_catalog_publish(cat,"native.mixed",1,
      mixed(cat),error,sizeof(error)));
   recipe=rr_pipeline_compound_lv2_compile(cat,"native.mixed",
                                            &rate,error,sizeof(error));
   assert(recipe && rate==48000 &&
      g_str_has_prefix(recipe,"lv2v4|48000|2|1|0|1|2|"));
   assert(strstr(recipe,"|0|1|2|") && strstr(recipe,"|0|1|9|"));
   /* Each MIDI link addresses the plugin's actual AtomPort symbol.
    * The worker must accept midi:<symbol>, never legacy bare "midi". */
   assert(strstr(recipe,"midi%3Aoutput|midi%3Ainput"));
   g_free(recipe);

   assert(rr_compound_catalog_publish(cat,"native.instrument",1,
      instrument(cat),error,sizeof(error)));
   recipe=rr_pipeline_compound_lv2_compile(cat,"native.instrument",
                                           &rate,error,sizeof(error));
   assert(recipe && rate==48000 &&
      g_str_has_prefix(recipe,"lv2v4|48000|1|0|1|0|0|synth|"));
   g_free(recipe);

   assert(rr_compound_catalog_publish(cat,"native.unclocked",1,
      one(cat,0,"lv2:http://example.org/plugin#amp"),
      error,sizeof(error)));
   assert(!rr_pipeline_compound_lv2_compile(cat,"native.unclocked",
                                            &rate,error,sizeof(error)));
   assert(strstr(error,"unresolved or unsupported public PCM clock"));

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
