// SPDX-License-Identifier: GPL-2.0-only
/* Rename graph nodes without losing indexed PCM or typed connectors. */
#include <librustyrig/audio.graph.h>
#include <assert.h>
#include <string.h>
int main(void) {
   rr_audio_graph_t *g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "temp.input", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "temp.mixer", RR_AG_MIXER));
   assert(rr_audio_graph_add_node(g, "temp.output", RR_AG_SINK));
   assert(rr_audio_graph_add_link(g, "temp.input", "temp.mixer", RR_AG_NORMAL));
   assert(rr_audio_graph_add_link(g, "temp.mixer", "temp.output", RR_AG_NORMAL));
   const rr_ag_node_rename_t invalid[] = {
      {"temp.input", "local.dsp0.mic.hq"},
      {"temp.mixer", "local.dsp0.mic.hq"}
   };
   assert(!rr_audio_graph_rename_nodes(g, invalid, 2));
   const rr_ag_node_rename_t names[] = {
      {"temp.input", "local.dsp0.mic.hq"},
      {"temp.mixer", "local.mix.rx.lq"},
      {"temp.output", "local.dsp0.speaker.hq"}
   };
   assert(rr_audio_graph_rename_nodes(g, names, 3));
   rr_audio_graph_snapshot_t snapshot = {0};
   assert(rr_audio_graph_snapshot(g, &snapshot));
   assert(snapshot.node_count == 3 && snapshot.link_count == 3);
   /* The mixer's two input pins are distinct edges; the SINGLE sink
    * retains one combined input edge. Rename must preserve all three. */
   for (unsigned i = 0; i < 2; i++) {
      assert(!strcmp(snapshot.nodes[snapshot.links[i].src].id, "local.dsp0.mic.hq"));
      assert(!strcmp(snapshot.nodes[snapshot.links[i].dst].id, "local.mix.rx.lq"));
      assert(snapshot.links[i].src_channels == (i ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT));
      assert(snapshot.links[i].dst_channels == (i ? RR_AG_CHANNEL_RIGHT : RR_AG_CHANNEL_LEFT));
   }
   assert(!strcmp(snapshot.nodes[snapshot.links[2].src].id, "local.mix.rx.lq"));
   assert(!strcmp(snapshot.nodes[snapshot.links[2].dst].id, "local.dsp0.speaker.hq"));
   assert(snapshot.links[2].src_channels == RR_AG_CHANNEL_STEREO);
   assert(snapshot.links[2].dst_channels == RR_AG_CHANNEL_STEREO);
   rr_audio_graph_free(g);

   /* L and R are two independent cables, even with identical endpoints. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "source", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "mixer", RR_AG_MIXER));
   assert(rr_audio_graph_add_port_link(g, "source", "mixer", RR_AG_NORMAL,
                                       RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_port_link(g, "source", "mixer", RR_AG_NORMAL,
                                       RR_AG_CHANNEL_RIGHT, RR_AG_CHANNEL_RIGHT));
   assert(!rr_audio_graph_add_port_link(g, "source", "mixer", RR_AG_NORMAL,
                                        RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_LEFT));
   memset(&snapshot, 0, sizeof(snapshot));
   assert(rr_audio_graph_snapshot(g, &snapshot));
   assert(snapshot.link_count == 2);
   assert(snapshot.links[0].src_channels == RR_AG_CHANNEL_LEFT);
   assert(snapshot.links[0].dst_channels == RR_AG_CHANNEL_LEFT);
   assert(snapshot.links[1].src_channels == RR_AG_CHANNEL_RIGHT);
   assert(snapshot.links[1].dst_channels == RR_AG_CHANNEL_RIGHT);
   rr_audio_graph_free(g);

   /* A legacy stereo request becomes two separate mixer wires. */
   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "source", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "mixer", RR_AG_MIXER));
   assert(rr_audio_graph_add_link(g, "source", "mixer", RR_AG_NORMAL));
   memset(&snapshot, 0, sizeof(snapshot));
   assert(rr_audio_graph_snapshot(g, &snapshot));
   assert(snapshot.link_count == 2);
   assert(snapshot.links[0].src_channels == RR_AG_CHANNEL_LEFT);
   assert(snapshot.links[1].src_channels == RR_AG_CHANNEL_RIGHT);
   /* Trying the same request twice must not add a duplicate or a partial wire. */
   assert(!rr_audio_graph_add_link(g, "source", "mixer", RR_AG_NORMAL));
   memset(&snapshot, 0, sizeof(snapshot));
   assert(rr_audio_graph_snapshot(g, &snapshot));
   assert(snapshot.link_count == 2);
   rr_audio_graph_free(g);

   g = rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g, "source", RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g, "effect", RR_AG_PROCESSOR));
   assert(rr_audio_graph_set_input_policy(g, "effect", RR_AG_INPUT_PER_CHANNEL));
   assert(rr_audio_graph_add_port_link(g, "source", "effect", RR_AG_NORMAL,
                                       RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_LEFT));
   assert(rr_audio_graph_add_port_link(g, "source", "effect", RR_AG_NORMAL,
                                       RR_AG_CHANNEL_RIGHT, RR_AG_CHANNEL_RIGHT));
   assert(!rr_audio_graph_add_port_link(g, "source", "effect", RR_AG_NORMAL,
                                        RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_RIGHT));
   rr_audio_graph_free(g);
   return 0;
}
