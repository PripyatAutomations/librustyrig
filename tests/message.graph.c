/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/audio.graph.h>
#include <assert.h>
#include <string.h>
static unsigned received;
static gboolean accept(const char *destination, guint32 socket,
                       guint32 type, const void *payload, gsize bytes, void *unused) {
   (void)unused;
   assert(destination && !strcmp(destination,"rpc.service"));
   assert(socket==1u && type==RR_AG_SIGNAL_MESSAGE);
   assert(bytes==4u && !memcmp(payload,"ping",4));
   received++;
   return TRUE;
}
static unsigned nested;
static gboolean echo_cycle(const char *destination, guint32 socket,
                           guint32 type,const void *payload,gsize bytes,
                           void *userdata) {
   rr_audio_graph_t *graph=userdata;
   assert(type==RR_AG_SIGNAL_MESSAGE &&
          socket==(!strcmp(destination,"rpc.service")?1u:2u) && bytes==4u);
   assert(payload && graph);
   assert(++nested<=16u);
   const char *source=!strcmp(destination,"rpc.service")?
                      "rpc.service":"rpc.client";
   (void)rr_audio_graph_port_emit(graph,source,
      !strcmp(source,"rpc.service")?2u:1u,
      RR_AG_SIGNAL_MESSAGE,payload,bytes,echo_cycle,userdata);
   return TRUE;
}
int main(void) {
   rr_audio_graph_t *g=rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g,"rpc.client",RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g,"rpc.service",RR_AG_SINK));
   assert(rr_audio_graph_port_register_named(g,"rpc.client",1,
      RR_AG_SIGNAL_MESSAGE,TRUE,0,FALSE,"MESSAGE OUT"));
   assert(rr_audio_graph_port_register_named(g,"rpc.service",1,
      RR_AG_SIGNAL_MESSAGE,FALSE,0,FALSE,"MESSAGE IN"));
   assert(!rr_audio_graph_port_register(g,"rpc.client",2,
      RR_AG_SIGNAL_MESSAGE,TRUE,16000,FALSE));
   guint64 wire=0;
   assert(rr_audio_graph_port_connect(g,"rpc.client",1,"rpc.service",1,&wire));
   assert(wire);
   assert(rr_audio_graph_port_emit(g,"rpc.client",1,RR_AG_SIGNAL_MESSAGE,
      "ping",4,accept,NULL)==1);
   assert(received==1);
   char big[RR_AG_MESSAGE_MAX_BYTES+1]={0};
   assert(!rr_audio_graph_port_emit(g,"rpc.client",1,RR_AG_SIGNAL_MESSAGE,
      big,sizeof(big),accept,NULL));
   assert(received==1);
   assert(rr_audio_graph_port_disconnect(g,wire));
   assert(!rr_audio_graph_port_emit(g,"rpc.client",1,RR_AG_SIGNAL_MESSAGE,
      "ping",4,accept,NULL));
   assert(rr_audio_graph_port_register(g,"rpc.client",2,
      RR_AG_SIGNAL_MESSAGE,FALSE,0,FALSE));
   assert(rr_audio_graph_port_register(g,"rpc.service",2,
      RR_AG_SIGNAL_MESSAGE,TRUE,0,FALSE));
   assert(rr_audio_graph_port_connect(g,"rpc.client",1,"rpc.service",1,NULL));
   assert(rr_audio_graph_port_connect(g,"rpc.service",2,"rpc.client",2,NULL));
   assert(rr_audio_graph_port_emit(g,"rpc.client",1,RR_AG_SIGNAL_MESSAGE,
      "ping",4,echo_cycle,g)==1);
   assert(nested==16u);
   rr_audio_graph_free(g);
   return 0;
}
