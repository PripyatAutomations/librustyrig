// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/audio.route.model.h>
#include <librustyrig/block.registry.h>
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
   g_free(a);g_free(b);
   return 0;
}
