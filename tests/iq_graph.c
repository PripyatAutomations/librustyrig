// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/audio.graph.h>
#include <librustyscript/signal.gate.h>
#include <assert.h>
#include <string.h>

static unsigned calls;
static gboolean receiver(const char *id, guint32 socket, guint32 signal,
                         const void *data, gsize bytes, void *unused) {
   (void)unused;
   assert(!strcmp(id,"local.iq.split.1") && socket==1);
   assert(signal==RR_SIGNAL_IQ && data && bytes==4);
   calls++;
   return TRUE;
}
int main(void) {
   rr_audio_graph_t *g=rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g,"local.sdr.A",RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g,"local.iq.split.1",RR_AG_PROCESSOR));
   assert(rr_audio_graph_add_node(g,"local.iq.combine.2",RR_AG_PROCESSOR));
   assert(rr_audio_graph_port_register_named(g,"local.sdr.A",4096,RR_SIGNAL_IQ,
                                             TRUE,0,FALSE,"IQ OUT"));
   assert(rr_audio_graph_port_register_named(g,"local.iq.split.1",1,RR_SIGNAL_IQ,
                                             FALSE,0,FALSE,"IQ IN"));
   assert(rr_audio_graph_port_register_named(g,"local.iq.split.1",2,RR_SIGNAL_REAL,
                                             TRUE,0,FALSE,"I OUT"));
   assert(rr_audio_graph_port_register_named(g,"local.iq.split.1",3,RR_SIGNAL_REAL,
                                             TRUE,0,FALSE,"Q OUT"));
   assert(rr_audio_graph_port_register_named(g,"local.iq.combine.2",1,RR_SIGNAL_REAL,
                                             FALSE,0,FALSE,"I IN"));
   assert(rr_audio_graph_port_register_named(g,"local.iq.combine.2",2,RR_SIGNAL_REAL,
                                             FALSE,0,FALSE,"Q IN"));
   assert(rr_audio_graph_port_register_named(g,"local.iq.combine.2",3,RR_SIGNAL_IQ,
                                             TRUE,0,FALSE,"IQ OUT"));
   assert(rr_audio_graph_port_connect(g,"local.sdr.A",4096,
                                     "local.iq.split.1",1,NULL));
   assert(rr_audio_graph_port_connect(g,"local.iq.split.1",2,
                                     "local.iq.combine.2",1,NULL));
   assert(rr_audio_graph_port_connect(g,"local.iq.split.1",3,
                                     "local.iq.combine.2",2,NULL));
   assert(!rr_audio_graph_port_connect(g,"local.sdr.A",4096,
                                      "local.iq.combine.2",1,NULL));
   rr_audio_graph_snapshot_t *snapshot=g_new0(rr_audio_graph_snapshot_t,1);
   assert(rr_audio_graph_snapshot(g,snapshot));
   assert(snapshot->typed_wire_count==3);
   g_free(snapshot);
   int payload=7;
   rr_audio_graph_port_emit(g,"local.sdr.A",4096,RR_SIGNAL_IQ,
                            &payload,sizeof(payload),receiver,NULL);
   assert(calls==1);
   rr_audio_graph_free(g);
   return 0;
}
