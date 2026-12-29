/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/message.trunk.h>
#include <assert.h>
#include <string.h>
static unsigned sent,received;
static bool enqueue(const char *dest,const char *topic,const char *body,void *ctx) {
   (void)ctx;
   assert(!strcmp(dest,"12345678-1234-4234-9234-123456789abc"));
   assert(!strcmp(topic,"user.trunk.repeater"));
   assert(!strcmp(body,"COS"));
   sent++;return true;
}
static gboolean delivered(const char *id,guint32 socket,guint32 signal,
                          const void *p,gsize n,void *ctx) {
   (void)ctx;
   assert(!strcmp(id,"cos.consumer") && socket==1);
   assert(signal==RR_AG_SIGNAL_MESSAGE && n==3 && !memcmp(p,"COS",3));
   received++;return TRUE;
}
int main(void) {
   rr_message_trunk_t out={0},in={0},unconfigured={0};
   rr_message_trunk_set_active(&unconfigured,true);
   assert(!unconfigured.active);
   const char *uuid="12345678-1234-4234-9234-123456789abc";
   assert(rr_message_trunk_configure(&out,"trunk.out",uuid,"repeater"));
   assert(rr_message_trunk_configure(&in,"trunk.in",uuid,"repeater"));
   assert(!rr_message_trunk_configure(&in,"bad name",uuid,"repeater"));
   assert(!rr_message_trunk_forward(&out,"trunk.out",1,RR_AG_SIGNAL_MESSAGE,
      "COS",3,enqueue,NULL));
   rr_message_trunk_set_active(&out,true);
   rr_message_trunk_set_active(&in,true);
   assert(rr_message_trunk_forward(&out,"trunk.out",1,RR_AG_SIGNAL_MESSAGE,
      "COS",3,enqueue,NULL) && sent==1);
   rr_message_trunk_set_active(&out,false);
   assert(!rr_message_trunk_forward(&out,"trunk.out",1,RR_AG_SIGNAL_MESSAGE,
      "COS",3,enqueue,NULL) && sent==1);
   rr_message_trunk_set_active(&out,true);
   assert(out.active);
   assert(!rr_message_trunk_forward(&out,"wrong",1,RR_AG_SIGNAL_MESSAGE,
      "COS",3,enqueue,NULL));
   rr_audio_graph_t *g=rr_audio_graph_new();
   assert(g);
   assert(rr_message_graph_add_block(g,"trunk.in",RR_MSG_REMOTE_TRUNK_IN));
   assert(rr_audio_graph_add_node(g,"cos.consumer",RR_AG_SINK));
   assert(rr_audio_graph_port_register(g,"cos.consumer",1,
      RR_AG_SIGNAL_MESSAGE,FALSE,0,FALSE));
   assert(rr_audio_graph_port_connect(g,"trunk.in",1,"cos.consumer",1,NULL));
   assert(rr_message_trunk_ingest(&in,uuid,"user.trunk.repeater",
      "COS",3,g,delivered,NULL)==1 && received==1);
   assert(!rr_message_trunk_ingest(&in,
      "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa","user.trunk.repeater",
      "COS",3,g,delivered,NULL));
   assert(!rr_message_trunk_ingest(&in,uuid,"user.trunk.other",
      "COS",3,g,delivered,NULL));
   rr_message_trunk_set_active(&in,false);
   assert(!rr_message_trunk_ingest(&in,uuid,"user.trunk.repeater",
      "COS",3,g,delivered,NULL));
   /* The graph cable is still present while the transport is inactive. */
   rr_audio_graph_snapshot_t *snap=g_new0(rr_audio_graph_snapshot_t,1);
   assert(snap && rr_audio_graph_snapshot(g,snap));
   assert(snap->typed_wire_count==1);
   g_free(snap);
   rr_message_trunk_set_active(&in,true);
   assert(rr_message_trunk_ingest(&in,uuid,"user.trunk.repeater",
      "COS",3,g,delivered,NULL)==1 && received==2);
   rr_audio_graph_free(g);
   /* A paired Remote Trunk has separate MESSAGE IN/OUT sockets and
    * does not dispatch its own inbound message back onto the network. */
   rr_message_trunk_t pair={0};
   assert(rr_message_trunk_configure(&pair,"trunk.pair",uuid,"repeater"));
   pair.paired=true;
   rr_message_trunk_set_active(&pair,true);
   rr_audio_graph_t *duplex=rr_audio_graph_new();
   assert(duplex);
   assert(rr_message_graph_add_block(duplex,"trunk.pair",RR_MSG_REMOTE_TRUNK_PAIR));
   assert(rr_audio_graph_add_node(duplex,"cos.consumer",RR_AG_SINK));
   assert(rr_audio_graph_port_register(duplex,"cos.consumer",1,
      RR_AG_SIGNAL_MESSAGE,FALSE,0,FALSE));
   assert(rr_audio_graph_port_connect(duplex,"trunk.pair",
      RR_MSG_PORT_PAIR_OUT,"cos.consumer",1,NULL));
   assert(rr_message_trunk_forward(&pair,"trunk.pair",RR_MSG_PORT_MESSAGE,
      RR_AG_SIGNAL_MESSAGE,"COS",3,enqueue,NULL) && sent==2);
   assert(!rr_message_trunk_forward(&pair,"trunk.pair",RR_MSG_PORT_PAIR_OUT,
      RR_AG_SIGNAL_MESSAGE,"COS",3,enqueue,NULL));
   assert(rr_message_trunk_ingest(&pair,uuid,"user.trunk.repeater",
      "COS",3,duplex,delivered,NULL)==1 && received==3);
   rr_audio_graph_free(duplex);
   return 0;
}
