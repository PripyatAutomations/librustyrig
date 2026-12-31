/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LIBRUSTYRIG_MESSAGE_GRAPH_H
#define LIBRUSTYRIG_MESSAGE_GRAPH_H
#include <librustyrig/audio.graph.h>
/* Ports use the generic typed graph wire model. A block descriptor is
 * declarative: no mesh session, network subscription, method execution or
 * PTT permission is implied by creating it. */
typedef enum {
   RR_MSG_NODE_TX,
   RR_MSG_NODE_RX,
   RR_MSG_RPC_CLIENT,
   RR_MSG_RPC_SERVICE,
   RR_MSG_REMOTE_TRUNK_OUT,
   RR_MSG_REMOTE_TRUNK_IN,
   RR_MSG_REMOTE_TRUNK_PAIR
} rr_message_block_kind_t;
enum {
   RR_MSG_PORT_MESSAGE=1, RR_MSG_PORT_REQUEST=1,
   RR_MSG_PORT_REPLY=2, RR_MSG_PORT_PAIR_OUT=2,
   RR_MSG_PORT_PCM_IN_L=3, RR_MSG_PORT_PCM_OUT_L=4,
   RR_MSG_PORT_PCM_IN_R=5, RR_MSG_PORT_PCM_OUT_R=6,
   RR_MSG_PORT_PCM_LQ_IN=7, RR_MSG_PORT_PCM_LQ_OUT=8,
   RR_MSG_PORT_PCM_HQ_IN_L=9, RR_MSG_PORT_PCM_HQ_OUT_L=10,
   RR_MSG_PORT_PCM_HQ_IN_R=11, RR_MSG_PORT_PCM_HQ_OUT_R=12
};
/* Caller supplies a persistent, unique graph ID (e.g. "mesh.repeater.tx").
 * A transport host may mark the node healthy only after authorization and
 * successful binding. Existing graph wiring survives disconnect. */
bool rr_message_graph_add_block(rr_audio_graph_t *graph, const char *id,
                                rr_message_block_kind_t kind);
#endif
