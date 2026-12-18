// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/audio.route.model.h>
#include <librustyrig/block.registry.h>
#include <librustyrig/compound.graph.h>
#include <glib.h>
#include <assert.h>
#include <stdlib.h>
#include <string.h>
int main(void) {
   rr_audio_route_document_t *a=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_t *b=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_init(a);
   rr_audio_route_addon_t node={.id="addon.test1",
      .plugin_id="org.example:experimental/filter",
      .state="frequency=1234\nmode=rx-only\n",.x=12.5,.y=48.};
   assert(rr_audio_route_document_addon_put(a,&node));
   assert(!rr_audio_route_document_addon_put(a,&(rr_audio_route_addon_t){
      .id="bad id",.plugin_id="example:type"}));
   char *snapshot=rr_audio_route_document_format(a);
   assert(snapshot);
   assert(rr_audio_route_document_parse(snapshot,b,NULL,0));
   assert(b->addon_count==1);
   assert(!strcmp(b->addons[0].id,node.id));
   assert(!strcmp(b->addons[0].plugin_id,node.plugin_id));
   assert(!strcmp(b->addons[0].state,node.state));
   assert(b->addons[0].x==node.x && b->addons[0].y==node.y);
   const rr_block_property_provider_t *provider=&rr_audio_route_document_property_provider;
   rr_property_descriptor_t descriptor={0};
   assert(provider->describe(b,"addon.addon.test1","state",&descriptor));
   assert(descriptor.type==VAL_STR && descriptor.writable);
   assert(rr_block_property_set(provider,b,"addon.addon.test1","state",VAL_STR,
      &(dict_value_t){.s="frequency=2400"},NULL,NULL)==RR_CONTROL_OK);
   assert(!strcmp(b->addons[0].state,"frequency=2400"));
   assert(rr_block_property_set(provider,b,"addon.addon.test1","plugin_id",VAL_STR,
      &(dict_value_t){.s="org.other:processor"},NULL,NULL)==RR_CONTROL_READ_ONLY);
   g_free(snapshot);
   assert(rr_audio_route_document_addon_remove(b,node.id));
   assert(b->addon_count==0);
   snapshot=rr_audio_route_document_format(b);
   assert(snapshot && rr_audio_route_document_parse(snapshot,a,NULL,0));
   assert(a->addon_count==0);
   g_free(snapshot);
   /* A compound catalog is part of the same server routing revision.
    * Valid definitions survive a server snapshot roundtrip; malformed
    * replacements leave the previous draft unchanged. */
   rr_compound_catalog_t *catalog=rr_compound_catalog_new();
   rr_compound_graph_t *inner=rr_compound_graph_new();
   assert(catalog && inner);
   /* GNU Radio primitives must reside on an explicitly typed worker page,
    * even when their definitions are stored in a server routing snapshot. */
   assert(!rr_compound_graph_add_native(inner,"filter","gr:low_pass","gr"));
   assert(rr_compound_graph_set_page_type(inner,RR_COMPOUND_PAGE_GNURADIO));
   assert(rr_compound_graph_add_native(inner,"filter","gr:low_pass","gr"));
   assert(rr_compound_graph_add_port(inner,"filter","iq_in",7,48000,false,false));
   assert(rr_compound_graph_add_port(inner,"filter","iq_out",7,48000,true,false));
   assert(rr_compound_graph_expose(inner,catalog,"iq",false,"filter","iq_in"));
   assert(rr_compound_graph_expose(inner,catalog,"out",true,"filter","iq_out"));
   assert(rr_compound_catalog_publish(catalog,"user.radio.filter",1,inner,NULL,0));
   char *text=rr_compound_catalog_format(catalog);
   assert(text && rr_audio_route_document_compounds_put(a,text,NULL,0));
   assert(!rr_audio_route_document_compounds_put(a,"broken data",NULL,0));
   assert(!strcmp(rr_audio_route_document_compounds(a),text));
   snapshot=rr_audio_route_document_format(a);
   assert(snapshot && rr_audio_route_document_parse(snapshot,b,NULL,0));
   assert(!strcmp(rr_audio_route_document_compounds(b),text));
   g_free(snapshot);
   rr_compound_catalog_text_free(text);
   rr_compound_catalog_free(catalog);
   g_free(a);g_free(b);
   return 0;
}
