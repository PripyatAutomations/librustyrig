/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/message.route.h>
#include <assert.h>
#include <glib.h>
#include <string.h>
typedef struct {
   const char *destination;
   guint32 socket;
   unsigned received;
} rpc_delivery_check_t;
static gboolean rpc_delivery_check(const char *dst,guint32 socket,
   guint32 signal,const void *message,gsize length,void *context) {
   rpc_delivery_check_t *check=context;
   assert(check && dst && !strcmp(dst,check->destination));
   assert(socket==check->socket && signal==RR_AG_SIGNAL_MESSAGE);
   assert(message && length==4u && !memcmp(message,"ping",4u));
   check->received++;
   return TRUE;
}
int main(void) {
   rr_audio_route_document_t *d=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_t *restored=g_new0(rr_audio_route_document_t,1);
   assert(d && restored);
   rr_audio_route_document_init(d);
   rr_audio_route_addon_t source={.id="mesh.in",.plugin_id=RR_AUDIO_ROUTE_MESSAGE_TRUNK_IN_PLUGIN,
      .state="12345678-1234-4234-9234-123456789abc|alpha",.x=100,.y=100};
   rr_audio_route_addon_t sink={.id="mesh.out",.plugin_id=RR_AUDIO_ROUTE_MESSAGE_TRUNK_OUT_PLUGIN,
      .state="aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa|beta",.x=300,.y=100};
   rr_audio_route_addon_t local_source={.id="local.source",
      .plugin_id=RR_AUDIO_ROUTE_MESSAGE_SOURCE_PLUGIN,.state="",.x=0,.y=0};
   rr_audio_route_addon_t local_sink={.id="local.sink",
      .plugin_id=RR_AUDIO_ROUTE_MESSAGE_SINK_PLUGIN,.state="",.x=400,.y=0};
   assert(rr_audio_route_document_addon_put(d,&source));
   assert(rr_audio_route_document_addon_put(d,&sink));
   assert(rr_audio_route_document_addon_put(d,&local_source));
   assert(rr_audio_route_document_addon_put(d,&local_sink));
   rr_audio_route_addon_t pair={.id="mesh.pair",
      .plugin_id=RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN,
      .state="12345678-1234-4234-9234-123456789abc|duplex",.x=550,.y=150};
   assert(rr_audio_route_document_addon_put(d,&pair));
   rr_audio_route_ic_link_t pair_out={
      .source="mesh.pair",.source_pin="MESSAGE OUT",
      .target="local.sink",.target_pin="MESSAGE IN"};
   rr_audio_route_ic_link_t pair_in={
      .source="local.source",.source_pin="MESSAGE OUT",
      .target="mesh.pair",.target_pin="MESSAGE IN"};
   rr_audio_route_ic_link_t edge={.source="local.source",.source_pin="MESSAGE OUT",
     .target="mesh.out",.target_pin="MESSAGE IN"};
   rr_audio_route_ic_link_t inbound={.source="mesh.in",.source_pin="MESSAGE OUT",
     .target="local.sink",.target_pin="MESSAGE IN"};
   char error[256]={0};
   assert(rr_audio_route_document_ic_link_put(d,&edge,error,sizeof(error)));
   assert(rr_audio_route_document_ic_link_put(d,&inbound,error,sizeof(error)));
   /* A second identically configured but UNWIRED pair must not borrow the
    * authorization of another block on this host. */
   assert(rr_audio_route_message_block_ready(d,"mesh.in",true));
   assert(rr_audio_route_message_block_ready(d,"mesh.out",false));
   assert(!rr_audio_route_message_block_ready(d,"mesh.pair",true));
   assert(!rr_audio_route_message_block_ready(d,"mesh.pair",false));
   /* A sink permits only one local producer, so test the pair in its own
    * independent document after the one-way source/sink round-trip. */
   assert(rr_audio_route_message_peer_ready(d,
      "12345678-1234-4234-9234-123456789abc","alpha",true));
   assert(rr_audio_route_message_peer_ready(d,
      "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa","beta",false));
   assert(!rr_audio_route_message_peer_ready(d,
      "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa","alpha",true));
   assert(!rr_audio_route_message_peer_ready(d,
      "12345678-1234-4234-9234-123456789abc","missing",true));
   rr_audio_graph_t *g=rr_audio_route_document_message_graph(d);
   assert(g);
   rr_audio_graph_snapshot_t *snap=g_new0(rr_audio_graph_snapshot_t,1);
   assert(snap && rr_audio_graph_snapshot(g,snap));
   assert(snap->node_count==5 && snap->typed_wire_count==2);
   assert(snap->typed_wires[0].signal_type==RR_AG_SIGNAL_MESSAGE);
   rr_audio_graph_free(g);
   gchar *saved=rr_audio_route_document_format(d);
   assert(saved);
   assert(rr_audio_route_document_parse(saved,restored,error,sizeof(error)));
   assert(restored->addon_count==5 && restored->ic_link_count==2);
   assert(rr_audio_route_message_peer_ready(restored,
      "12345678-1234-4234-9234-123456789abc","alpha",true));
   rr_message_trunk_t out={0};
   bool output=true;
   assert(rr_audio_route_message_trunk_config(&restored->addons[1],&out,&output));
   assert(!output && !out.active && !strcmp(out.endpoint,"beta"));
   g=rr_audio_route_document_message_graph(restored);
   assert(g && rr_audio_graph_snapshot(g,snap));
   assert(snap->typed_wire_count==2);
   rr_audio_graph_free(g);
   sink.state[0]=0;
   assert(!rr_audio_route_document_addon_put(d,&sink));
   strcpy(sink.state,"aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa|beta");
   assert(!rr_audio_route_message_trunk_pin(&sink,"MESSAGE OUT",true,NULL,NULL));
   rr_audio_route_ic_link_t backward={.source="mesh.out",.source_pin="MESSAGE IN",
      .target="mesh.in",.target_pin="MESSAGE OUT"};
   assert(!rr_audio_route_document_ic_link_put(d,&backward,error,sizeof(error)));
   rr_audio_route_ic_link_t loop={.source="mesh.in",.source_pin="MESSAGE OUT",
      .target="mesh.out",.target_pin="MESSAGE IN"};
   assert(!rr_audio_route_document_ic_link_put(d,&loop,error,sizeof(error)));
   local_source.state[0]='x';
   assert(!rr_audio_route_document_addon_put(d,&local_source));
   local_source.state[0]='\0'; /* Restore the valid fixture for the duplex graph. */
   rr_audio_route_document_t *duplex=g_new0(rr_audio_route_document_t,1);
   assert(duplex);
   rr_audio_route_document_init(duplex);
   assert(rr_audio_route_document_addon_put(duplex,&local_source));
   assert(rr_audio_route_document_addon_put(duplex,&local_sink));
   assert(rr_audio_route_document_addon_put(duplex,&pair));
   assert(rr_audio_route_document_ic_link_put(duplex,&pair_in,error,sizeof(error)));
   assert(rr_audio_route_document_ic_link_put(duplex,&pair_out,error,sizeof(error)));
   assert(rr_audio_route_message_peer_ready(duplex,
      "12345678-1234-4234-9234-123456789abc","duplex",true));
   assert(rr_audio_route_message_block_ready(duplex,"mesh.pair",true));
   assert(rr_audio_route_message_block_ready(duplex,"mesh.pair",false));
   assert(rr_audio_route_message_peer_ready(duplex,
      "12345678-1234-4234-9234-123456789abc","duplex",false));
   rr_audio_graph_t *duplex_graph=rr_audio_route_document_message_graph(duplex);
   assert(duplex_graph && rr_audio_graph_snapshot(duplex_graph,snap));
   assert(snap->node_count==3 && snap->typed_wire_count==2);
   rr_audio_graph_free(duplex_graph);
   gchar *duplex_saved=rr_audio_route_document_format(duplex);
   assert(duplex_saved);
   rr_audio_route_document_t *duplex_restored=g_new0(rr_audio_route_document_t,1);
   assert(duplex_restored &&
          rr_audio_route_document_parse(duplex_saved,duplex_restored,
                                        error,sizeof(error)));
   assert(rr_audio_route_message_peer_ready(duplex_restored,
      "12345678-1234-4234-9234-123456789abc","duplex",true));
   {
   rr_audio_route_document_t *rpcdoc=g_new0(rr_audio_route_document_t,1);
   assert(rpcdoc);
   rr_audio_route_document_init(rpcdoc);
   rr_audio_route_addon_t rpc_in={0},rpc_out={0},service={0},client={0};
   strcpy(rpc_in.id,"mesh.rpc.in");
   strcpy(rpc_in.plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_IN_PLUGIN);
   strcpy(rpc_in.state,
      "12345678-1234-4234-9234-123456789abc|rpc");
   strcpy(rpc_out.id,"mesh.rpc.out");
   strcpy(rpc_out.plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_OUT_PLUGIN);
   strcpy(rpc_out.state,
      "12345678-1234-4234-9234-123456789abc|rpc");
   strcpy(service.id,"rpc.service");
   strcpy(service.plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN);
   strcpy(client.id,"rpc.client");
   strcpy(client.plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN);
   assert(rr_audio_route_document_addon_put(rpcdoc,&rpc_in));
   assert(rr_audio_route_document_addon_put(rpcdoc,&rpc_out));
   assert(rr_audio_route_document_addon_put(rpcdoc,&service));
   assert(rr_audio_route_document_addon_put(rpcdoc,&client));
   rr_audio_route_ic_link_t rq={
      .source="mesh.rpc.in",.source_pin="MESSAGE OUT",
      .target="rpc.service",.target_pin="REQUEST IN"};
   rr_audio_route_ic_link_t rs={
      .source="rpc.service",.source_pin="REPLY OUT",
      .target="mesh.rpc.out",.target_pin="MESSAGE IN"};
   assert(rr_audio_route_document_ic_link_put(rpcdoc,&rq,error,sizeof(error)));
   assert(rr_audio_route_document_ic_link_put(rpcdoc,&rs,error,sizeof(error)));
   assert(rr_audio_route_message_rpc_block_ready(rpcdoc,"mesh.rpc.in",true));
   assert(!rr_audio_route_message_rpc_block_ready(rpcdoc,"mesh.rpc.in",false));
   assert(rr_audio_route_message_rpc_block_ready(rpcdoc,"mesh.rpc.out",false));
   assert(!rr_audio_route_message_rpc_block_ready(rpcdoc,"mesh.rpc.out",true));
   assert(!rr_audio_route_message_rpc_block_ready(rpcdoc,"rpc.service",true));
   rr_audio_graph_t *rg=rr_audio_route_document_message_graph(rpcdoc);
   assert(rg && rr_audio_graph_snapshot(rg,snap) &&
      snap->typed_wire_count==2);
   rpc_delivery_check_t req_check={.destination="rpc.service",
      .socket=RR_MSG_PORT_REQUEST};
   assert(rr_audio_graph_port_emit(rg,"mesh.rpc.in",RR_MSG_PORT_MESSAGE,
      RR_AG_SIGNAL_MESSAGE,"ping",4,rpc_delivery_check,&req_check)==1);
   assert(req_check.received==1);
   rpc_delivery_check_t rep_check={.destination="mesh.rpc.out",
      .socket=RR_MSG_PORT_MESSAGE};
   assert(rr_audio_graph_port_emit(rg,"rpc.service",RR_MSG_PORT_REPLY,
      RR_AG_SIGNAL_MESSAGE,"ping",4,rpc_delivery_check,&rep_check)==1);
   assert(rep_check.received==1);
   rr_audio_graph_free(rg);
   g_free(rpcdoc);
   }

   /* Remote Trunk Pair exposes real typed PCM sockets on both sides
    * of the graph. Exercise mono LQ and stereo HQ ingress/egress, plus
    * reject an incompatible native clock before the document is applied. */
   rr_audio_route_document_t *pcm_doc=g_new0(rr_audio_route_document_t,1);
   assert(pcm_doc);
   rr_audio_route_document_init(pcm_doc);
   pcm_doc->rig_count=1;
   g_strlcpy(pcm_doc->rigs[0].uuid,
      "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
      sizeof(pcm_doc->rigs[0].uuid));
   rr_audio_route_addon_t pcm_pair={
      .id="pcm.pair",
      .plugin_id=RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN,
      .state="12345678-1234-4234-9234-123456789abc|duplex"
   };
   rr_remote_audio_profile_t pcm_profile={
      RR_REMOTE_AUDIO_PCM_LQ,16000,1
   };
   assert(rr_remote_audio_profile_set_trunk(&pcm_pair,&pcm_profile));
   assert(rr_audio_route_document_addon_put(pcm_doc,&pcm_pair));
   rr_audio_route_ic_link_t pcm_tx={
      .source="bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb.mix.rx.lq",
      .source_pin="PCM OUT",.target="pcm.pair",
      .target_pin="PCM IN L"
   };
   rr_audio_route_ic_link_t pcm_rx={
      .source="pcm.pair",.source_pin="PCM OUT L",
      .target="bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb.transport.pcm.in",
      .target_pin="PCM IN"
   };
   assert(rr_audio_route_document_ic_link_put(
      pcm_doc,&pcm_tx,error,sizeof(error)));
   assert(rr_audio_route_document_ic_link_put(
      pcm_doc,&pcm_rx,error,sizeof(error)));
   assert(rr_audio_route_remote_pcm_block_ready(pcm_doc,"pcm.pair",false));
   assert(rr_audio_route_remote_pcm_block_ready(pcm_doc,"pcm.pair",true));
   assert(!rr_audio_route_remote_pcm_pin(&pcm_pair,"PCM IN R",false,NULL,NULL));
   rr_audio_graph_t *pcm_graph=rr_audio_route_document_message_graph(pcm_doc);
   assert(pcm_graph); /* MESSAGE graph remains independent of PCM execution. */
   rr_audio_graph_free(pcm_graph);
   /* HQ stereo exposes both L/R send and receive sockets. */
   pcm_profile=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_PCM_HQ,44100,2};
   assert(rr_remote_audio_profile_set_trunk(&pcm_pair,&pcm_profile));
   assert(rr_audio_route_document_addon_put(pcm_doc,&pcm_pair));
   rr_audio_route_ic_link_t hq_tx_l={
      .source="tci.bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb.rx",
      .source_pin="RX L",.target="pcm.pair",.target_pin="PCM IN L"
   };
   rr_audio_route_ic_link_t hq_tx_r={
      .source="tci.bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb.rx",
      .source_pin="RX R",.target="pcm.pair",.target_pin="PCM IN R"
   };
   rr_audio_route_ic_link_t hq_rx_l={
      .source="pcm.pair",.source_pin="PCM OUT L",
      .target="tci.bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb.tx",
      .target_pin="TX L"
   };
   rr_audio_route_ic_link_t hq_rx_r={
      .source="pcm.pair",.source_pin="PCM OUT R",
      .target="tci.bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb.tx",
      .target_pin="TX R"
   };
   assert(rr_audio_route_document_ic_link_put(pcm_doc,&hq_tx_l,error,sizeof(error)));
   assert(rr_audio_route_document_ic_link_put(pcm_doc,&hq_tx_r,error,sizeof(error)));
   assert(rr_audio_route_document_ic_link_put(pcm_doc,&hq_rx_l,error,sizeof(error)));
   assert(rr_audio_route_document_ic_link_put(pcm_doc,&hq_rx_r,error,sizeof(error)));
   assert(rr_audio_route_remote_pcm_block_ready(pcm_doc,"pcm.pair",false));
   assert(rr_audio_route_remote_pcm_block_ready(pcm_doc,"pcm.pair",true));
   /* A 16 kHz local source cannot be wired into the 44.1 kHz HQ lane. */
   rr_audio_route_ic_link_t wrong_clock={
      .source="bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb.mix.rx.lq",
      .source_pin="PCM OUT",.target="pcm.pair",
      .target_pin="PCM IN L"
   };
   assert(!rr_audio_route_document_ic_link_put(
      pcm_doc,&wrong_clock,error,sizeof(error)));
   g_free(pcm_doc);
   g_free(duplex_saved);g_free(duplex_restored);g_free(duplex);
   /* Native RPC nodes are genuine MESSAGE graph endpoints, with no
    * service dispatch, implicit grants or hidden network connection. */
   rr_audio_route_document_t *rpcdoc=g_new0(rr_audio_route_document_t,1);
   assert(rpcdoc);
   rr_audio_route_document_init(rpcdoc);
   rr_audio_route_addon_t client={0},service={0};
   strcpy(client.id,"rpc.client");
   strcpy(client.plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN);
   strcpy(service.id,"rpc.service");
   strcpy(service.plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN);
   assert(rr_audio_route_rpc_pin(&client,"REQUEST OUT",true,NULL,NULL));
   assert(rr_audio_route_rpc_pin(&client,"REPLY IN",false,NULL,NULL));
   assert(!rr_audio_route_rpc_pin(&client,"REPLY OUT",true,NULL,NULL));
   assert(rr_audio_route_rpc_pin(&service,"REQUEST IN",false,NULL,NULL));
   assert(rr_audio_route_rpc_pin(&service,"REPLY OUT",true,NULL,NULL));
   assert(!rr_audio_route_rpc_pin(&service,"REQUEST OUT",true,NULL,NULL));
   assert(rr_audio_route_document_addon_put(rpcdoc,&client));
   assert(rr_audio_route_document_addon_put(rpcdoc,&service));
   rr_audio_route_ic_link_t request={
      .source="rpc.client",.source_pin="REQUEST OUT",
      .target="rpc.service",.target_pin="REQUEST IN"};
   rr_audio_route_ic_link_t reply={
      .source="rpc.service",.source_pin="REPLY OUT",
      .target="rpc.client",.target_pin="REPLY IN"};
   assert(rr_audio_route_document_ic_link_put(rpcdoc,&request,error,sizeof(error)));
   assert(rr_audio_route_document_ic_link_put(rpcdoc,&reply,error,sizeof(error)));
   rr_audio_graph_t *rpcgraph=rr_audio_route_document_message_graph(rpcdoc);
   assert(rpcgraph && rr_audio_graph_snapshot(rpcgraph,snap));
   assert(snap->node_count==2 && snap->typed_port_count==4 &&
      snap->typed_wire_count==2);
   rr_audio_graph_free(rpcgraph);
   char *rpcwire=rr_audio_route_document_format(rpcdoc);
   rr_audio_route_document_t *rpcread=g_new0(rr_audio_route_document_t,1);
   assert(rpcwire && rpcread && rr_audio_route_document_parse(
      rpcwire,rpcread,error,sizeof(error)));
   assert(rpcread->addon_count==2 && rpcread->ic_link_count==2);
   service.state[0]='x';
   assert(!rr_audio_route_document_addon_put(rpcdoc,&service));
   g_free(rpcread);g_free(rpcwire);g_free(rpcdoc);
   g_free(saved);g_free(snap);g_free(d);g_free(restored);
   return 0;
}
