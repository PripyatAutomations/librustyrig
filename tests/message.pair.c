/* SPDX-License-Identifier: GPL-2.0-only */
/* Two independent committed graphs, with the authenticated mesh replaced
 * by a deterministic transport callback. No live-network claims. */
#include <librustyrig/message.route.h>
#include <glib.h>
#include <assert.h>
#include <string.h>
static const char *A="12345678-1234-4234-9234-123456789abc";
static const char *B="aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
typedef struct {
   rr_audio_graph_t *graph;
   rr_message_trunk_t binding;
   const char *site;
   unsigned received;
} site_t;
typedef struct {
   site_t *sender, *receiver;
   const char *claimed_origin;
} link_t;
static gboolean consume(const char *destination,guint32 pin,guint32 signal,
                        const void *payload,gsize size,void *user) {
   site_t *site=user;
   assert(!strcmp(destination,"local.sink"));
   assert(pin==1u && signal==RR_AG_SIGNAL_MESSAGE);
   assert(size==4u && !memcmp(payload,"ping",4));
   site->received++;
   return TRUE;
}
static bool transport(const char *destination,const char *topic,
                      const char *payload,void *user) {
   link_t *link=user;
   assert(!strcmp(destination,link->receiver->site));
   return rr_message_trunk_ingest(&link->receiver->binding,
       link->claimed_origin?link->claimed_origin:link->sender->site,
       topic,payload,strlen(payload),link->receiver->graph,
       consume,link->receiver)==1u;
}
static gboolean forward(const char *destination,guint32 pin,guint32 signal,
                        const void *payload,gsize size,void *user) {
   link_t *link=user;
   return rr_message_trunk_forward(&link->sender->binding,destination,pin,
        signal,payload,size,transport,link);
}
static void configure(site_t *site,const char *local,const char *remote) {
   site->site=local;
   assert(rr_message_trunk_configure(&site->binding,"remote.pair",remote,"test"));
   site->binding.paired=true;
   site->graph=rr_audio_graph_new();
   assert(site->graph);
   assert(rr_audio_graph_add_node(site->graph,"local.source",RR_AG_SOURCE));
   assert(rr_audio_graph_port_register_named(site->graph,"local.source",1,
      RR_AG_SIGNAL_MESSAGE,TRUE,0,FALSE,"MESSAGE OUT"));
   assert(rr_message_graph_add_block(site->graph,"remote.pair",
                                    RR_MSG_REMOTE_TRUNK_PAIR));
   assert(rr_audio_graph_add_node(site->graph,"local.sink",RR_AG_SINK));
   assert(rr_audio_graph_port_register_named(site->graph,"local.sink",1,
      RR_AG_SIGNAL_MESSAGE,FALSE,0,FALSE,"MESSAGE IN"));
   assert(rr_audio_graph_port_connect(site->graph,"local.source",1,
                                      "remote.pair",1,NULL));
   assert(rr_audio_graph_port_connect(site->graph,"remote.pair",2,
                                      "local.sink",1,NULL));
   rr_message_trunk_set_active(&site->binding,true);
}
static gsize publish(link_t *link) {
   return rr_audio_graph_port_emit(link->sender->graph,"local.source",1,
              RR_AG_SIGNAL_MESSAGE,"ping",4,forward,link);
}
int main(void) {
   site_t a={0},b={0};
   configure(&a,A,B);
   configure(&b,B,A);
   link_t ab={.sender=&a,.receiver=&b};
   link_t ba={.sender=&b,.receiver=&a};
   assert(publish(&ab)==1u && b.received==1u);
   assert(publish(&ba)==1u && a.received==1u);
   ab.claimed_origin=B;
   assert(!publish(&ab) && b.received==1u);
   ab.claimed_origin=NULL;
   rr_message_trunk_set_active(&b.binding,false);
   assert(!publish(&ab) && b.received==1u);
   rr_message_trunk_set_active(&b.binding,true);
   assert(publish(&ab)==1u && b.received==2u);
   rr_audio_graph_free(a.graph);
   rr_audio_graph_free(b.graph);
   return 0;
}
