// SPDX-License-Identifier: GPL-2.0-only
/* Pure rate-domain negotiation: no live audio or GTK required. */
#include <librustyrig/audio.graph.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static rr_audio_graph_snapshot_t *new_graph(void) {
   return g_new0(rr_audio_graph_snapshot_t, 1);
}
static void node(rr_audio_graph_snapshot_t *g, unsigned id, const char *name,
                 rr_ag_node_type_t type, unsigned rate) {
   assert(id < RR_AUDIO_GRAPH_MAX_NODES && id == g->node_count);
   rr_ag_view_node_t *n = &g->nodes[g->node_count++];
   g_strlcpy(n->id, name, sizeof(n->id));
   n->type = type;
   n->rate_hz = rate;
}
static unsigned wire(rr_audio_graph_snapshot_t *g, unsigned src, unsigned dst) {
   assert(g->link_count < RR_AUDIO_GRAPH_MAX_LINKS);
   unsigned i = g->link_count++;
   g->links[i] = (rr_ag_view_link_t){.src=src, .dst=dst, .kind=RR_AG_NORMAL,
                                    .src_channels=1, .dst_channels=1};
   return i;
}
static void rate_plan_test(void) {
   rr_audio_graph_snapshot_t *g = new_graph();
   rr_ag_rate_plan_t *p = g_new0(rr_ag_rate_plan_t, 1);
   guint8 supported[RR_AUDIO_GRAPH_MAX_NODES] = {0};
   assert(g && p);
   node(g,0,"sdr",RR_AG_SOURCE,48000);
   node(g,1,"filter",RR_AG_PROCESSOR,16000);
   node(g,2,"effect",RR_AG_PROCESSOR,48000);
   node(g,3,"modem",RR_AG_SINK,16000);
   wire(g,0,1); wire(g,1,2); wire(g,2,3);
   supported[1] = RR_AG_RATE_16K | RR_AG_RATE_441K | RR_AG_RATE_48K;
   assert(rr_audio_graph_plan_rates(g,supported,p));
   assert(p->node_rate_hz[1] == 48000);
   assert(p->conversion_count == 1);
   assert(p->converter_input_hz[2] == 48000);
   assert(p->converter_output_hz[2] == 16000);
   assert(p->converter_input_hz[0] == 0 && p->converter_input_hz[1] == 0);

   /* Removing the fixed 48k effect should retain only one downsample.
    * No conversion is necessary for a native 48k sink branch. */
   g->nodes[2].rate_hz = 0;
   supported[2] = RR_AG_RATE_16K | RR_AG_RATE_48K;
   assert(rr_audio_graph_plan_rates(g,supported,p));
   assert(p->node_rate_hz[1] == 48000 && p->node_rate_hz[2] == 48000);
   assert(p->conversion_count == 1);
   node(g,4,"waterfall",RR_AG_SINK,48000);
   wire(g,1,4);
   assert(rr_audio_graph_plan_rates(g,supported,p));
   assert(p->conversion_count == 1);
   assert(p->converter_input_hz[3] == 0);

   /* Fixed 16k effect is never upgraded, so an upstream boundary remains. */
   supported[1] = 0;
   g->nodes[1].rate_hz = 16000;
   assert(rr_audio_graph_plan_rates(g,supported,p));
   assert(p->node_rate_hz[1] == 16000);
   assert(p->converter_input_hz[0] == 48000);
   assert(p->converter_output_hz[0] == 16000);
   /* Fixed nodes cannot be made flexible; no mutation on failure. */
   rr_ag_rate_plan_t saved = *p;
   supported[3] = RR_AG_RATE_16K | RR_AG_RATE_48K;
   assert(!rr_audio_graph_plan_rates(g,supported,p));
   assert(memcmp(p,&saved,sizeof(saved)) == 0);
   supported[3] = 0;
   g_free(g);
   g_free(p);
}
static void avoid_double_conversion_test(void) {
   rr_audio_graph_snapshot_t *g = new_graph();
   rr_ag_rate_plan_t *p = g_new0(rr_ag_rate_plan_t,1);
   guint8 supported[RR_AUDIO_GRAPH_MAX_NODES] = {0};
   node(g,0,"source16",RR_AG_SOURCE,16000);
   node(g,1,"flex.a",RR_AG_PROCESSOR,0);
   node(g,2,"flex.b",RR_AG_PROCESSOR,0);
   node(g,3,"modem16",RR_AG_SINK,16000);
   wire(g,0,1); wire(g,1,2); wire(g,2,3);
   supported[1] = supported[2] = RR_AG_RATE_16K | RR_AG_RATE_48K;
   assert(rr_audio_graph_plan_rates(g,supported,p));
   assert(p->node_rate_hz[1] == 16000);
   assert(p->node_rate_hz[2] == 16000);
   assert(p->conversion_count == 0);
   /* Connecting a fixed 48k destination only to one branch must not
    * promote a 16k-only input and back down without reason. */
   node(g,4,"effect48",RR_AG_SINK,48000);
   wire(g,2,4);
   assert(rr_audio_graph_plan_rates(g,supported,p));
   assert(p->conversion_count <= 1);
   assert(p->node_rate_hz[1] == 16000);
   g_free(g);
   g_free(p);
}
static void explicit_converter_test(void) {
   rr_audio_graph_snapshot_t *g = new_graph();
   rr_ag_rate_plan_t *p = g_new0(rr_ag_rate_plan_t,1);
   guint8 supported[RR_AUDIO_GRAPH_MAX_NODES] = {0};
   node(g,0,"rx16",RR_AG_SOURCE,16000);
   node(g,1,"resampler",RR_AG_PROCESSOR,16000);
   g->nodes[1].downstream_rate_hz = 48000;
   g->nodes[1].resampling = TRUE;
   node(g,2,"hq",RR_AG_SINK,48000);
   wire(g,0,1); wire(g,1,2);
   assert(rr_audio_graph_plan_rates(g,supported,p));
   assert(p->node_rate_hz[1] == 48000);
   assert(p->conversion_count == 0);
   assert(p->converter_input_hz[0] == 0 && p->converter_input_hz[1] == 0);
   g_free(g);
   g_free(p);
}
int main(void) {
   rate_plan_test();
   avoid_double_conversion_test();
   explicit_converter_test();
   puts("PASS: PCM rate planner coalesces flexible paths and retains fixed SRC");
   return 0;
}
