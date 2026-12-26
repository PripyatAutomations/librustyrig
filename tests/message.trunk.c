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
   rr_message_trunk_t out={0},in={0};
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
   rr_audio_graph_free(g);
   return 0;
}
