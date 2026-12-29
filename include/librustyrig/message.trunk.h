/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LIBRUSTYRIG_MESSAGE_TRUNK_H
#define LIBRUSTYRIG_MESSAGE_TRUNK_H
#include <librustyrig/message.graph.h>
/* A MESSAGE-only remote trunk binding. Media is negotiated separately.
 * Each host must persist this configuration, authenticate origin on ingress,
 * and schedule network I/O off real-time audio threads. */
typedef struct {
   char local_block[64];
   char remote_node[37];
   char endpoint[65];
   char topic[96];
   bool active;
   bool paired; /* One bidirectional block: input=1, output=2. */
   bool secure; /* Require E2E encryption for this MESSAGE lane. */
} rr_message_trunk_t;
/* Local block is an existing MESSAGE Remote Trunk IN or OUT descriptor.
 * Remote node is its immutable UUID; endpoint is a stable remote trunk name. */
bool rr_message_trunk_configure(rr_message_trunk_t *trunk,
   const char *local_block,const char *remote_node,const char *endpoint);
void rr_message_trunk_set_active(rr_message_trunk_t *trunk,bool active);
typedef bool (*rr_message_trunk_send_fn)(const char *remote_node,
   const char *topic,const char *body,void *user);
/* Invoke from the local OUT block's generic typed receive callback.
 * The callback must only enqueue a bounded send, never perform blocking I/O. */
bool rr_message_trunk_forward(const rr_message_trunk_t *trunk,
   const char *destination,guint32 socket,guint32 signal,
   const void *payload,gsize bytes,rr_message_trunk_send_fn enqueue,void *user);
/* Invoke only after the host has verified authenticated event origin.
 * Origin AND topic must match the configured peer, not packet claims.
 * Emits MESSAGE from the local IN block through existing graph wires. */
gsize rr_message_trunk_ingest(const rr_message_trunk_t *trunk,
   const char *origin,const char *topic,const void *payload,gsize bytes,
   const rr_audio_graph_t *graph,rr_audio_graph_typed_receive_fn receive,
   void *user);
#endif
