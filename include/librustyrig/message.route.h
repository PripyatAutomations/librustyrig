/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LIBRUSTYRIG_MESSAGE_ROUTE_H
#define LIBRUSTYRIG_MESSAGE_ROUTE_H
#include <librustyrig/audio.route.model.h>
#include <librustyrig/message.trunk.h>
/* Native Remote Trunks are ordinary revisioned add-on nodes. Their
 * configuration is stable intent, not a live connection or permission.
 * State: "<remote-node-uuid>|<endpoint>" (both mandatory). */
#define RR_AUDIO_ROUTE_MESSAGE_TRUNK_IN_PLUGIN "rustyrig.message.trunk.in"
#define RR_AUDIO_ROUTE_MESSAGE_TRUNK_OUT_PLUGIN "rustyrig.message.trunk.out"
#define RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN "rustyrig.message.trunk.pair"
#define RR_AUDIO_ROUTE_MESSAGE_SOURCE_PLUGIN "rustyrig.message.source"
#define RR_AUDIO_ROUTE_MESSAGE_SINK_PLUGIN "rustyrig.message.sink"
/* Source and Sink have an empty state; their UUID-independent identities
 * are the saved addon IDs. Only these adapters bridge RustyScript events. */
bool rr_audio_route_message_local_pin(const rr_audio_route_addon_t *node,
                                      const char *pin,bool output,
                                      uint32_t *signal,uint32_t *rate);
bool rr_audio_route_message_trunk_config(const rr_audio_route_addon_t *node,
                                         rr_message_trunk_t *out,
                                         bool *output);
bool rr_audio_route_message_trunk_pin(const rr_audio_route_addon_t *node,
                                      const char *pin,bool output,
                                      uint32_t *signal,uint32_t *rate);
/* Bounded headless graph projection of ONLY committed native MESSAGE
 * add-on cables. Pins linked to ICs stay in the document but are not
 * executable here until an IC MESSAGE runtime adapter is installed.
 * The caller owns the graph; no network callbacks are attached. */
/* Return true only if a saved remote trunk is wired to an appropriate
 * local MESSAGE source/sink on this host, is configured for exactly the
 * authenticated opposite node and endpoint, and has no implied authority.
 * Both hosts must separately stage, lock, and Apply their own documents. */
bool rr_audio_route_message_peer_ready(const rr_audio_route_document_t *doc,
      const char *authenticated_peer_uuid,const char *endpoint,
      bool incoming);
rr_audio_graph_t *rr_audio_route_document_message_graph(
                                      const rr_audio_route_document_t *doc);
#endif
