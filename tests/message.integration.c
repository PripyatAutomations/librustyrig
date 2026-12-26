/* SPDX-License-Identifier: GPL-2.0-only */
/* Deterministic two-rrserver graph/mesh boundary simulation. The real
 * authenticated link is separately integration-tested by rrserver. */
#include <librustyrig/message.trunk.h>
#include <assert.h>
#include <string.h>
static const char *site_a="12345678-1234-4234-9234-123456789abc";
static const char *site_b="aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
typedef struct {
   rr_audio_graph_t *b;
   rr_message_trunk_t *incoming;
   unsigned delivered,forwarded;
   bool forged_origin;
} fixture;
static gboolean sink(const char *dest,guint32 port,guint32 signal,
                     const void *msg,gsize length,void *context) {
   fixture *f=context;
   assert(!strcmp(dest,"user.cos") && port==1u);
   assert(signal==RR_AG_SIGNAL_MESSAGE && length==6u);
   assert(!memcmp(msg,"active",6));
   f->delivered++;
   return TRUE;
}
/* The actual mesh replaces this callback. It verifies signatures and
 * passes the proven authenticated origin, not a user-supplied origin. */
static bool send_to_peer(const char *node,const char *topic,
                         const char *body,void *context) {
   fixture *f=context;
   assert(!strcmp(node,site_b));
   assert(!strcmp(topic,"user.trunk.repeater"));
   f->forwarded++;
   return rr_message_trunk_ingest(f->incoming,
      f->forged_origin?site_b:site_a,topic,body,strlen(body),f->b,sink,f)==1u;
}
typedef struct {
   fixture *f;
   rr_message_trunk_t *outgoing;
} sender;
static gboolean dispatch(const char *dest,guint32 port,guint32 signal,
                         const void *data,gsize bytes,void *context) {
   sender *s=context;
   return rr_message_trunk_forward(s->outgoing,dest,port,signal,data,
                                   bytes,send_to_peer,s->f);
}
int main(void) {
   rr_audio_graph_t *a=rr_audio_graph_new(),*b=rr_audio_graph_new();
   assert(a && b);
   assert(rr_audio_graph_add_node(a,"user.source",RR_AG_SOURCE));
   assert(rr_audio_graph_port_register(a,"user.source",1,
      RR_AG_SIGNAL_MESSAGE,TRUE,0,FALSE));
   assert(rr_message_graph_add_block(a,"trunk.out",RR_MSG_REMOTE_TRUNK_OUT));
   assert(rr_audio_graph_port_connect(a,"user.source",1,"trunk.out",1,NULL));
   assert(rr_message_graph_add_block(b,"trunk.in",RR_MSG_REMOTE_TRUNK_IN));
   assert(rr_audio_graph_add_node(b,"user.cos",RR_AG_SINK));
   assert(rr_audio_graph_port_register(b,"user.cos",1,
      RR_AG_SIGNAL_MESSAGE,FALSE,0,FALSE));
   assert(rr_audio_graph_port_connect(b,"trunk.in",1,"user.cos",1,NULL));
   rr_message_trunk_t outgoing={0},incoming={0};
   assert(rr_message_trunk_configure(&outgoing,"trunk.out",site_b,"repeater"));
   assert(rr_message_trunk_configure(&incoming,"trunk.in",site_a,"repeater"));
   fixture f={.b=b,.incoming=&incoming};
   sender s={.f=&f,.outgoing=&outgoing};
   assert(!rr_audio_graph_port_emit(a,"user.source",1,
      RR_AG_SIGNAL_MESSAGE,"active",6,dispatch,&s));
   rr_message_trunk_set_active(&outgoing,true);
   rr_message_trunk_set_active(&incoming,true);
   assert(rr_audio_graph_port_emit(a,"user.source",1,
      RR_AG_SIGNAL_MESSAGE,"active",6,dispatch,&s)==1);
   assert(f.forwarded==1 && f.delivered==1);
   f.forged_origin=true;
   assert(!rr_audio_graph_port_emit(a,"user.source",1,
      RR_AG_SIGNAL_MESSAGE,"active",6,dispatch,&s));
   assert(f.forwarded==2 && f.delivered==1);
   f.forged_origin=false;
   rr_message_trunk_set_active(&incoming,false);
   assert(!rr_audio_graph_port_emit(a,"user.source",1,
      RR_AG_SIGNAL_MESSAGE,"active",6,dispatch,&s));
   assert(f.delivered==1);
   rr_audio_graph_free(a);rr_audio_graph_free(b);
   return 0;
}
