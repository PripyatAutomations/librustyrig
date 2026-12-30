// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/audio.graph.h>
#include <librustyrig/block.registry.h>
#include <assert.h>
#include <string.h>

typedef struct { unsigned pcm, number; } counts_t;
static gboolean received(const char *node, guint32 socket, guint32 type,
                         const void *payload, gsize bytes, void *userdata) {
   counts_t *c=userdata;
   assert(node && socket==1 && payload && bytes==1);
   if (type==RR_SIGNAL_PCM) c->pcm++;
   else if (type==RR_SIGNAL_NUMBER) c->number++;
   else assert(0);
   return TRUE;
}
int main(void) {
   const guint32 accepts=RR_SIGNAL_TYPE_BIT(RR_SIGNAL_PCM) |
                         RR_SIGNAL_TYPE_BIT(RR_SIGNAL_NUMBER);
   rr_block_pin_descriptor_t producer={
      .socket_id=7,
      .contract={.port={.id="data.out",
          .pin={RR_SIGNAL_ANY,RR_SIGNAL_ROLE_GENERIC},
          .direction=RR_SIGNAL_OUTPUT},.accepted_types=accepts}
   };
   assert(rr_block_pin_descriptor_valid(&producer));
   rr_block_pin_descriptor_t invalid=producer;
   invalid.rate_hz=48000; /* A multi-type socket has no single PCM clock. */
   assert(!rr_block_pin_descriptor_valid(&invalid));
   invalid=producer;
   invalid.contract.accepted_types=0;
   assert(!rr_block_pin_descriptor_valid(&invalid));
   rr_audio_graph_t *g=rr_audio_graph_new();
   assert(g);
   assert(rr_audio_graph_add_node(g,"src",RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g,"pcm",RR_AG_SINK));
   assert(rr_audio_graph_add_node(g,"cv",RR_AG_SINK));
   assert(rr_audio_graph_port_register_contract(g,"src",producer.socket_id,
      &producer.contract,0,FALSE,"DATA"));
   assert(rr_audio_graph_port_register(g,"pcm",1,RR_SIGNAL_PCM,FALSE,0,FALSE));
   assert(rr_audio_graph_port_register(g,"cv",1,RR_SIGNAL_NUMBER,FALSE,0,FALSE));
   guint64 pcm_id=0, cv_id=0;
   assert(rr_audio_graph_port_connect(g,"src",7,"pcm",1,&pcm_id));
   assert(rr_audio_graph_port_connect(g,"src",7,"cv",1,&cv_id));
   assert(pcm_id && cv_id && pcm_id!=cv_id);
   rr_audio_graph_snapshot_t snap={0};
   assert(rr_audio_graph_snapshot(g,&snap));
   assert(snap.typed_port_count==3 && snap.typed_wire_count==2);
   assert(snap.typed_ports[0].signal_type==RR_SIGNAL_ANY &&
          snap.typed_ports[0].accepted_types==accepts);
   assert(snap.typed_wires[0].signal_type==RR_SIGNAL_PCM);
   assert(snap.typed_wires[1].signal_type==RR_SIGNAL_NUMBER);
   char sample=1;
   counts_t counts={0};
   assert(rr_audio_graph_port_emit(g,"src",7,RR_SIGNAL_PCM,
                                 &sample,1,received,&counts)==1);
   assert(rr_audio_graph_port_emit(g,"src",7,RR_SIGNAL_NUMBER,
                                 &sample,1,received,&counts)==1);
   assert(rr_audio_graph_port_emit(g,"src",7,RR_SIGNAL_BOOL,
                                 &sample,1,received,&counts)==0);
   assert(counts.pcm==1 && counts.number==1);
   assert(!rr_audio_graph_port_connect_typed(g,"src",7,"cv",1,
                                            RR_SIGNAL_PCM,NULL));
   /* Two broad endpoints intersect in multiple concrete types, so
    * a plain connect must refuse until the operator chooses one. */
   assert(rr_audio_graph_add_node(g,"broad",RR_AG_SINK));
   assert(rr_audio_graph_port_register_accepted(g,"broad",1,accepts,
                                               FALSE,0,TRUE,"IN"));
   assert(!rr_audio_graph_port_connect(g,"src",7,"broad",1,NULL));
   assert(rr_audio_graph_port_connect_typed(g,"src",7,"broad",1,
                                            RR_SIGNAL_NUMBER,NULL));
   assert(rr_audio_graph_snapshot(g,&snap) && snap.typed_wire_count==3);
   assert(snap.typed_wires[2].signal_type==RR_SIGNAL_NUMBER);
   /* An atomic graph append must reproduce the exact wire type, not
    * re-infer from a now-ambiguous pair of contracts. */
   rr_audio_graph_t *aggregate=rr_audio_graph_new();
   assert(aggregate);
   assert(rr_audio_graph_append_pcm_snapshot(aggregate,&snap,"peer"));
   rr_audio_graph_snapshot_t copy={0};
   assert(rr_audio_graph_snapshot(aggregate,&copy));
   assert(copy.typed_wire_count==3 &&
          copy.typed_wires[2].signal_type==RR_SIGNAL_NUMBER);
   assert(copy.typed_ports[0].accepted_types==accepts);
   rr_audio_graph_free(aggregate);
   /* A module supplies stable IDs and accepted-type contracts as one
    * inventory. A duplicate later pin cannot leave the first registered. */
   assert(rr_audio_graph_add_node(g,"module",RR_AG_PROCESSOR));
   rr_block_pin_descriptor_t module_pins[2]={
      {.socket_id=1001,
       .contract={.port={.id="input.pcm",
           .pin={RR_SIGNAL_PCM,RR_SIGNAL_ROLE_GENERIC},
           .direction=RR_SIGNAL_INPUT}},
       .label="Audio input"},
      {.socket_id=1002,
       .contract={.port={.id="output.detect",
           .pin={RR_SIGNAL_BOOL,RR_SIGNAL_ROLE_GENERIC},
           .direction=RR_SIGNAL_OUTPUT}},
       .label="Detector output"}
   };
   assert(rr_audio_graph_snapshot(g,&snap));
   const guint32 before_ports=snap.typed_port_count;
   module_pins[1].socket_id=module_pins[0].socket_id;
   assert(!rr_audio_graph_port_register_batch(g,"module",module_pins,2));
   assert(rr_audio_graph_snapshot(g,&snap));
   assert(snap.typed_port_count==before_ports &&
          snap.typed_wire_count==3);
   module_pins[1].socket_id=1002;
   module_pins[1].contract.port.pin.type=RR_SIGNAL_ANY;
   module_pins[1].contract.accepted_types=0;
   assert(!rr_audio_graph_port_register_batch(g,"module",module_pins,2));
   assert(rr_audio_graph_snapshot(g,&snap) &&
          snap.typed_port_count==before_ports);
   module_pins[1].contract.port.pin.type=RR_SIGNAL_BOOL;
   assert(rr_audio_graph_port_register_batch(g,"module",module_pins,2));
   assert(rr_audio_graph_snapshot(g,&snap));
   assert(snap.typed_port_count==before_ports+2 &&
          snap.typed_wire_count==3);
   assert(snap.typed_ports[before_ports].socket_id==1001 &&
          snap.typed_ports[before_ports+1].socket_id==1002);
   assert(!rr_audio_graph_port_register_batch(g,"module",module_pins,2));
   assert(rr_audio_graph_snapshot(g,&snap) &&
          snap.typed_port_count==before_ports+2);
   rr_audio_graph_free(g);

   /* PTT and COS roles cannot become interchangeable simply because
    * the payload is Boolean. Execution still needs host authorization. */
   g=rr_audio_graph_new();
   assert(g && rr_audio_graph_add_node(g,"cos",RR_AG_SOURCE));
   assert(rr_audio_graph_add_node(g,"ptt",RR_AG_SINK));
   const rr_signal_port_contract_t cos={
      .port={.id="cos",.pin={RR_SIGNAL_BOOL,RR_SIGNAL_ROLE_COS},
             .direction=RR_SIGNAL_OUTPUT}};
   const rr_signal_port_contract_t ptt={
      .port={.id="ptt",.pin={RR_SIGNAL_BOOL,RR_SIGNAL_ROLE_PTT},
             .direction=RR_SIGNAL_INPUT}};
   assert(rr_audio_graph_port_register_contract(g,"cos",1,&cos,0,FALSE,NULL));
   assert(rr_audio_graph_port_register_contract(g,"ptt",1,&ptt,0,FALSE,NULL));
   assert(!rr_audio_graph_port_connect(g,"cos",1,"ptt",1,NULL));
   rr_audio_graph_snapshot_t roles={0};
   assert(rr_audio_graph_snapshot(g,&roles));
   assert(roles.typed_ports[0].role==RR_SIGNAL_ROLE_COS);
   assert(roles.typed_ports[1].role==RR_SIGNAL_ROLE_PTT);
   rr_audio_graph_free(g);
   return 0;
}
