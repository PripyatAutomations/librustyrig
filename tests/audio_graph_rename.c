// SPDX-License-Identifier: GPL-2.0-only
/* Rename graph nodes without losing indexed PCM or typed connectors. */
#include <librustyrig/audio.graph.h>
#include <assert.h>
#include <string.h>
int main(void) {
   rr_audio_graph_t *g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "local.src.dsp0.hq", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "rx.mix", RR_AG_MIXER));
   assert(rr_audio_graph_add_node(g, "sink.client.dsp0", RR_AG_SINK));
   assert(rr_audio_graph_add_link(g, "local.src.dsp0.hq", "rx.mix", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(g, "rx.mix", "sink.client.dsp0", RR_AG_NORMAL));
   const rr_ag_node_rename_t invalid[] = {
      {"local.src.dsp0.hq", "local.dsp0.mic.hq"},
      {"rx.mix", "local.dsp0.mic.hq"}
   };
   assert(!rr_audio_graph_rename_nodes(g, invalid, 2));
   const rr_ag_node_rename_t names[] = {
      {"local.src.dsp0.hq", "local.dsp0.mic.hq"},
      {"rx.mix", "local.mix.rx.16"},
      {"sink.client.dsp0", "local.dsp0.speaker.hq"}
   };
   assert(rr_audio_graph_rename_nodes(g, names, 3));
   rr_audio_graph_snapshot_t snapshot = {0};
   assert(rr_audio_graph_snapshot(g, &snapshot));
   assert(snapshot.node_count == 3 && snapshot.link_count == 2);
   assert(!strcmp(snapshot.nodes[snapshot.links[0].src].id, "local.dsp0.mic.hq"));
   assert(!strcmp(snapshot.nodes[snapshot.links[0].dst].id, "local.mix.rx.16"));
   assert(!strcmp(snapshot.nodes[snapshot.links[1].dst].id, "local.dsp0.speaker.hq"));
   rr_audio_graph_free(g);
   return 0;
}
