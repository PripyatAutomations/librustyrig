/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/message.graph.h>
#include <assert.h>
#include <string.h>
static unsigned calls;
static gboolean recv(const char *dst,guint32 pin,guint32 sig,
                     const void *data,gsize len,void *context) {
   (void)context;
   assert(!strcmp(dst,"mesh.remote.out"));
   assert(pin==1 && sig==RR_AG_SIGNAL_MESSAGE);
   assert(len==3 && !memcmp(data,"cos",3));
   calls++;
   return TRUE;
}
int main(void) {
   rr_audio_graph_t *g=rr_audio_graph_new();
   assert(g);
   assert(rr_message_graph_add_block(g,"mesh.node.rx",RR_MSG_NODE_RX));
   assert(rr_message_graph_add_block(g,"mesh.remote.out",RR_MSG_REMOTE_TRUNK_OUT));
   assert(rr_message_graph_add_block(g,"mesh.rpc.client",RR_MSG_RPC_CLIENT));
   assert(rr_message_graph_add_block(g,"mesh.rpc.service",RR_MSG_RPC_SERVICE));
   assert(!rr_message_graph_add_block(g,"mesh.rpc.client",RR_MSG_RPC_CLIENT));
   assert(!rr_message_graph_add_block(g,"invalid name",RR_MSG_NODE_TX));
   assert(!rr_message_graph_add_block(g,"invalid.kind",
      (rr_message_block_kind_t)-1));
   assert(!rr_message_graph_add_block(g,"future.kind",
      (rr_message_block_kind_t)99));
   guint64 cable=0;
   assert(rr_audio_graph_port_connect(g,"mesh.node.rx",1,"mesh.remote.out",1,&cable));
   assert(rr_audio_graph_port_emit(g,"mesh.node.rx",1,RR_AG_SIGNAL_MESSAGE,
                                  "cos",3,recv,NULL)==1 && calls==1);
   assert(rr_audio_graph_port_connect(g,"mesh.rpc.client",1,
                                     "mesh.rpc.service",1,NULL));
   assert(rr_audio_graph_port_connect(g,"mesh.rpc.service",2,
                                     "mesh.rpc.client",2,NULL));
   rr_audio_graph_snapshot_t *s=g_malloc0(sizeof(*s));
   assert(rr_audio_graph_snapshot(g,s));
   assert(s->node_count==4 && s->typed_port_count==6 && s->typed_wire_count==3);
   g_free(s);
   rr_audio_graph_free(g);
   return 0;
}
