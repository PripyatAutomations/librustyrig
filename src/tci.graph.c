/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/tci.graph.h>
#include <librustyscript/signal.gate.h>
#include <glib.h>
#include <string.h>
static bool add(rr_audio_graph_t *g,const char *identity,const char *suffix,
                rr_ag_node_type_t type,rr_ag_health_t health,char id[64]) {
   int n=g_snprintf(id,64,"tci.%s.%s",identity,suffix);
   return n>0 && n<64 && rr_audio_graph_add_node(g,id,type) &&
          rr_audio_graph_set_health(g,id,health);
}
bool rr_tci_graph_add_blocks(rr_audio_graph_t *g,const char *identity,
                             bool connected,bool tx_enabled,
                             unsigned pcm_rate_hz,unsigned iq_rate_hz) {
   if(!g || !identity || !*identity || strlen(identity)>44 ||
      strspn(identity,"abcdefghijklmnopqrstuvwxyz"
                     "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")!=strlen(identity))
      return false;
   /* The shared snapshot is bounded. Refuse the entire block set before
    * adding anything rather than leave half a rig's TCI pins behind. */
   rr_audio_graph_snapshot_t *inventory=g_new0(rr_audio_graph_snapshot_t,1);
   if(!inventory)return false;
   const bool room=rr_audio_graph_snapshot(g,inventory) &&
      inventory->node_count<=RR_AUDIO_GRAPH_MAX_NODES-4u &&
      inventory->typed_port_count<=RR_AUDIO_GRAPH_MAX_TYPED_PORTS-8u;
   g_free(inventory);
   if(!room)return false;
   char id[64];
   if(!add(g,identity,"rx",RR_AG_SOURCE,
           connected?RR_AG_HEALTHY:RR_AG_STOPPED,id) ||
      !rr_audio_graph_port_register_named(g,id,RR_TCI_L,RR_SIGNAL_PCM,
                                           TRUE,pcm_rate_hz,FALSE,"RX L") ||
      !rr_audio_graph_port_register_named(g,id,RR_TCI_R,RR_SIGNAL_PCM,
                                           TRUE,pcm_rate_hz,FALSE,"RX R"))
      return false;
   if(!add(g,identity,"tx",RR_AG_SINK,
           connected && tx_enabled?RR_AG_HEALTHY:RR_AG_STOPPED,id) ||
      !rr_audio_graph_port_register_named(g,id,RR_TCI_L,RR_SIGNAL_PCM,
                                           FALSE,pcm_rate_hz,TRUE,"TX L") ||
      !rr_audio_graph_port_register_named(g,id,RR_TCI_R,RR_SIGNAL_PCM,
                                           FALSE,pcm_rate_hz,TRUE,"TX R") ||
      !rr_audio_graph_port_register_named(g,id,RR_TCI_PTT,RR_SIGNAL_BOOL,
                                           FALSE,0,FALSE,"PTT"))
      return false;
   if(!add(g,identity,"iq",RR_AG_SOURCE,
           connected?RR_AG_HEALTHY:RR_AG_STOPPED,id) ||
      !rr_audio_graph_port_register_named(g,id,RR_TCI_IQ,RR_SIGNAL_IQ,
                                           TRUE,iq_rate_hz,FALSE,"IQ OUT"))
      return false;
   /* FFT worker is not yet bound. Do not claim operational waterfall. */
   if(!add(g,identity,"waterfall",RR_AG_PROCESSOR,RR_AG_STOPPED,id) ||
      !rr_audio_graph_port_register_named(g,id,RR_TCI_WF_IN,RR_SIGNAL_IQ,
                                           FALSE,iq_rate_hz,FALSE,"IQ IN") ||
      !rr_audio_graph_port_register_named(g,id,RR_TCI_WF_OUT,
                                           RR_SIGNAL_SPECTRUM,TRUE,0,FALSE,"WF OUT"))
      return false;
   return true;
}
