// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/audio.graph.h>
#include <librustyscript/signal.gate.h>
#include <assert.h>
#include <string.h>

static rr_audio_graph_snapshot_t g;
static unsigned add(const char *id, rr_ag_node_type_t type, unsigned in, unsigned out) {
   unsigned i = g.node_count++;
   rr_ag_view_node_t *n = &g.nodes[i];
   strcpy(n->id, id);
   n->type = type;
   n->rate_hz = in;
   n->downstream_rate_hz = out;
   return i;
}
static void link(unsigned a, unsigned b, rr_ag_link_type_t kind, gboolean inactive) {
   g.links[g.link_count++] = (rr_ag_view_link_t){.src=a,.dst=b,.kind=kind,.inactive=inactive};
}
static void origins(void) {
   memset(&g,0,sizeof(g));
   unsigned rx=add("live-rx",RR_AG_SOURCE,0,48000);
   unsigned old=add("saved-rx",RR_AG_SOURCE,0,48000);
   unsigned fx=add("fx",RR_AG_PROCESSOR,48000,48000);
   unsigned sink=add("decoder",RR_AG_SINK,48000,0);
   rr_ag_origins_t result={0};
   link(rx,fx,RR_AG_NORMAL,FALSE);
   link(old,fx,RR_AG_NORMAL,TRUE);
   link(fx,sink,RR_AG_NORMAL,FALSE);
   g.links[2].dst_channels=RR_AG_CHANNEL_LEFT;
   assert(rr_audio_graph_snapshot_origins(&g,"decoder",RR_AG_CHANNEL_LEFT,&result));
   assert(result.status==RR_AG_ORIGIN_SINGLE_CANDIDATE &&
          result.candidate_count==1 && result.nodes[0]==rx &&
          result.visited_nodes==3 && !result.unresolved_boundary);
   assert(rr_audio_graph_snapshot_origins(&g,"decoder",RR_AG_CHANNEL_RIGHT,&result));
   assert(result.status==RR_AG_ORIGIN_UNKNOWN && !result.candidate_count);
   g.links[1].inactive=FALSE;
   assert(rr_audio_graph_snapshot_origins(&g,"decoder",RR_AG_CHANNEL_LEFT,&result));
   assert(result.status==RR_AG_ORIGIN_AMBIGUOUS && result.candidate_count==2);
   g.links[1].inactive=TRUE;
   /* A feedback cycle must not be hidden by the live source. */
   unsigned feedback=add("feedback",RR_AG_PROCESSOR,48000,48000);
   link(fx,feedback,RR_AG_NORMAL,FALSE);
   link(feedback,fx,RR_AG_NORMAL,FALSE);
   assert(rr_audio_graph_snapshot_origins(&g,"decoder",RR_AG_CHANNEL_LEFT,&result));
   assert(result.status==RR_AG_ORIGIN_UNKNOWN && result.unresolved_boundary &&
          result.candidate_count==1);
   g.links[4].inactive=TRUE;
   assert(rr_audio_graph_snapshot_origins(&g,"decoder",RR_AG_CHANNEL_LEFT,&result));
   assert(result.status==RR_AG_ORIGIN_SINGLE_CANDIDATE);
   /* Typed PCM feedback counts too; Boolean feedback does not. */
   g.typed_wires[g.typed_wire_count++]=(rr_ag_view_typed_wire_t){
      .src=feedback,.dst=fx,.signal_type=RR_SIGNAL_BOOL};
   assert(rr_audio_graph_snapshot_origins(&g,"decoder",RR_AG_CHANNEL_LEFT,&result));
   assert(result.status==RR_AG_ORIGIN_SINGLE_CANDIDATE);
   g.typed_wires[0].signal_type=RR_SIGNAL_PCM;
   assert(rr_audio_graph_snapshot_origins(&g,"decoder",RR_AG_CHANNEL_LEFT,&result));
   assert(result.status==RR_AG_ORIGIN_UNKNOWN && result.unresolved_boundary);
   g.typed_wire_count=RR_AUDIO_GRAPH_MAX_TYPED_WIRES+1;
   assert(!rr_audio_graph_snapshot_origins(&g,"decoder",RR_AG_CHANNEL_LEFT,&result));
}
int main(void) {
   unsigned s=add("sdr",RR_AG_SOURCE,0,48000);
   unsigned fx=add("fx16",RR_AG_PROCESSOR,16000,16000);
   unsigned src=add("src16to48",RR_AG_PROCESSOR,16000,48000);
   unsigned hq=add("hq",RR_AG_MIXER,48000,48000);
   rr_ag_pcm_candidate_t found={0};
   link(s,fx,RR_AG_NORMAL,TRUE);
   link(fx,src,RR_AG_NORMAL,TRUE);
   link(src,hq,RR_AG_NORMAL,TRUE);
   assert(rr_audio_graph_snapshot_find_downstream_pcm(&g,"sdr",48000,&found));
   assert(found.node==hq && found.depth==3 && !found.typed);
   assert(rr_audio_graph_snapshot_find_downstream_pcm(&g,"sdr",16000,&found));
   assert(found.node==fx && found.depth==1);
   /* Cycles and irrelevant control cables cannot cause a loop or a match. */
   link(src,s,RR_AG_NORMAL,TRUE);
   link(s,hq,RR_AG_CONTROL,FALSE);
   assert(rr_audio_graph_snapshot_find_downstream_pcm(&g,"sdr",48000,&found));
   assert(found.node==hq && found.depth==3);
   /* A typed HQ input at the first downstream node wins over the legacy
    * 16 kHz node-wide rate, even if another downstream mixer exists. */
   g.typed_ports[g.typed_port_count++] = (rr_ag_view_port_t){
      .node=fx,.socket_id=23,.signal_type=RR_SIGNAL_PCM,.rate_hz=48000,.output=FALSE
   };
   assert(rr_audio_graph_snapshot_find_downstream_pcm(&g,"sdr",48000,&found));
   assert(found.node==fx && found.socket_id==23 && found.typed);
   assert(!rr_audio_graph_snapshot_find_downstream_pcm(&g,"missing",48000,&found));
   assert(!rr_audio_graph_snapshot_find_downstream_pcm(&g,"sdr",22050,&found));
   origins();
   return 0;
}
