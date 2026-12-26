/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/tci.graph.h>
#include <librustyscript/signal.gate.h>
#include <assert.h>
#include <stdlib.h>
#include <string.h>
static const rr_ag_view_port_t *find_port(const rr_audio_graph_snapshot_t *s,
                                         const char *id,unsigned socket) {
   for(unsigned n=0;n<s->typed_port_count;n++) {
      const rr_ag_view_port_t *p=&s->typed_ports[n];
      if(p->node<s->node_count && p->socket_id==socket &&
         !strcmp(s->nodes[p->node].id,id))return p;
   }
   return NULL;
}
int main(void) {
   rr_audio_graph_t *g=rr_audio_graph_new();
   assert(g);
   assert(!rr_tci_graph_add_blocks(g,"bad/identity",false,false,0,0));
   assert(rr_tci_graph_add_blocks(g,"vrig0",false,true,0,0));
   rr_audio_graph_snapshot_t *s=calloc(1,sizeof(*s));
   assert(s && rr_audio_graph_snapshot(g,s));
   assert(s->node_count==4 && s->typed_port_count==8);
   const rr_ag_view_port_t *rx=find_port(s,"tci.vrig0.rx",RR_TCI_L);
   const rr_ag_view_port_t *tx=find_port(s,"tci.vrig0.tx",RR_TCI_PTT);
   const rr_ag_view_port_t *iq=find_port(s,"tci.vrig0.iq",RR_TCI_IQ);
   const rr_ag_view_port_t *wf=find_port(s,"tci.vrig0.waterfall",RR_TCI_WF_OUT);
   assert(rx && rx->output && rx->signal_type==RR_SIGNAL_PCM);
   assert(tx && !tx->output && tx->signal_type==RR_SIGNAL_BOOL);
   assert(iq && iq->output && iq->signal_type==RR_SIGNAL_IQ);
   assert(wf && wf->output && wf->signal_type==RR_SIGNAL_SPECTRUM);
   assert(rr_audio_graph_port_connect(g,"tci.vrig0.iq",RR_TCI_IQ,
                                      "tci.vrig0.waterfall",RR_TCI_WF_IN,NULL));
   free(s);
   rr_audio_graph_free(g);
   return 0;
}
