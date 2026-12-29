/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/message.graph.h>
#include <glib.h>
#include <string.h>
bool rr_message_graph_add_block(rr_audio_graph_t *graph,const char *id,
                                rr_message_block_kind_t kind) {
   if(!graph || !id || !*id || strlen(id)>=64 ||
      strspn(id,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")!=strlen(id) ||
      (int)kind<(int)RR_MSG_NODE_TX || kind>RR_MSG_REMOTE_TRUNK_PAIR)
      return false;
   /* Reject insufficient capacity before mutating; individual socket
    * registration is then deterministic for the validated block kind. */
   rr_audio_graph_snapshot_t *s=g_new0(rr_audio_graph_snapshot_t,1);
   if(!s)return false;
   bool ok=rr_audio_graph_snapshot(graph,s) &&
           s->node_count<RR_AUDIO_GRAPH_MAX_NODES &&
           s->typed_port_count+(kind==RR_MSG_RPC_CLIENT ||
                                 kind==RR_MSG_RPC_SERVICE ||
                                 kind==RR_MSG_REMOTE_TRUNK_PAIR?2u:1u)
             <=RR_AUDIO_GRAPH_MAX_TYPED_PORTS;
   for(guint i=0;ok && i<s->node_count;i++)
      if(!strcmp(s->nodes[i].id,id))ok=false;
   g_free(s);
   if(!ok)return false;
   rr_ag_node_type_t type=(kind==RR_MSG_NODE_TX || kind==RR_MSG_REMOTE_TRUNK_OUT)?
      RR_AG_SINK : (kind==RR_MSG_NODE_RX || kind==RR_MSG_REMOTE_TRUNK_IN)?
      RR_AG_SOURCE : RR_AG_PROCESSOR;
   if(!rr_audio_graph_add_node(graph,id,type) ||
      !rr_audio_graph_set_health(graph,id,RR_AG_STOPPED))return false;
   /* TX consumes local MESSAGE; RX produces MESSAGE.
    * RPC services consume requests, produce replies; clients reverse.
    * Remote OUT consumes, Remote IN produces. They never produce PCM. */
   if(kind==RR_MSG_RPC_CLIENT || kind==RR_MSG_RPC_SERVICE) {
      bool client=kind==RR_MSG_RPC_CLIENT;
      return rr_audio_graph_port_register_named(graph,id,RR_MSG_PORT_REQUEST,
             RR_AG_SIGNAL_MESSAGE,client,0,FALSE,
             client?"REQUEST OUT":"REQUEST IN") &&
             rr_audio_graph_port_register_named(graph,id,RR_MSG_PORT_REPLY,
             RR_AG_SIGNAL_MESSAGE,!client,0,FALSE,
             client?"REPLY IN":"REPLY OUT");
   }
   if(kind==RR_MSG_REMOTE_TRUNK_PAIR)
      return rr_audio_graph_port_register_named(graph,id,RR_MSG_PORT_MESSAGE,
                 RR_AG_SIGNAL_MESSAGE,FALSE,0,FALSE,"MESSAGE IN") &&
             rr_audio_graph_port_register_named(graph,id,RR_MSG_PORT_PAIR_OUT,
                 RR_AG_SIGNAL_MESSAGE,TRUE,0,FALSE,"MESSAGE OUT");
   bool output=(kind==RR_MSG_NODE_RX || kind==RR_MSG_REMOTE_TRUNK_IN);
   return rr_audio_graph_port_register_named(graph,id,RR_MSG_PORT_MESSAGE,
      RR_AG_SIGNAL_MESSAGE,output,0,FALSE,output?"MESSAGE OUT":"MESSAGE IN");
}
