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
#define RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN "rustyrig.rpc.client"
#define RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN "rustyrig.rpc.service"
/* RPC pins are MESSAGE, never PCM or PTT. Empty state only: the service
 * registry and per-caller authorization remain owned by the host. */
bool rr_audio_route_rpc_pin(const rr_audio_route_addon_t *node,
   const char *pin,bool output,uint32_t *signal,uint32_t *rate);

/* Source and Sink have an empty state; their UUID-independent identities
 * are the saved addon IDs. Only these adapters bridge RustyScript events. */
bool rr_audio_route_message_local_pin(const rr_audio_route_addon_t *node,
                                      const char *pin,bool output,
                                      uint32_t *signal,uint32_t *rate);
/* Optional audio profile on Remote Trunk Pair, serialized as
 * UUID|endpoint|audio=CODEC,RATE,CHANNELS. Old UUID|endpoint records
 * remain MESSAGE-only. This is a desired transport profile, NOT a
 * running codec worker or a media authorization grant.
 * fwdsp handles compressed codecs on both ends after session negotiation.
 * Raw PCM uses no fwdsp codec worker. */
typedef enum {
   RR_REMOTE_AUDIO_OFF=0,
   RR_REMOTE_AUDIO_OPUS,
   RR_REMOTE_AUDIO_G722,
   RR_REMOTE_AUDIO_FLAC,
   RR_REMOTE_AUDIO_PCM_LQ,
   RR_REMOTE_AUDIO_PCM_HQ
} rr_remote_audio_codec_t;
typedef struct {
   rr_remote_audio_codec_t codec;
   unsigned rate_hz;
   unsigned channels;
} rr_remote_audio_profile_t;
/* A trunk carries two independent optional media lanes. Direction
 * bits describe the local graph: TX sends to the peer; RX receives from
 * the peer. The peer must advertise the reciprocal bit for each lane. */
#define RR_REMOTE_AUDIO_DIR_TX 0x01u
#define RR_REMOTE_AUDIO_DIR_RX 0x02u
typedef struct {
   rr_remote_audio_profile_t lq;
   rr_remote_audio_profile_t hq;
} rr_remote_audio_config_t;
typedef struct {
   rr_remote_audio_config_t config;
   uint8_t lq_directions;
   uint8_t hq_directions;
} rr_remote_audio_offer_t;
const char *rr_remote_audio_codec_name(rr_remote_audio_codec_t codec);
bool rr_remote_audio_profile_valid(const rr_remote_audio_profile_t *profile);
bool rr_remote_audio_profile_from_trunk(
   const rr_audio_route_addon_t *addon,rr_remote_audio_profile_t *profile);
bool rr_remote_audio_profile_set_trunk(
   rr_audio_route_addon_t *addon,const rr_remote_audio_profile_t *profile);
bool rr_remote_audio_config_valid(const rr_remote_audio_config_t *config);
bool rr_remote_audio_config_from_trunk(const rr_audio_route_addon_t *addon,
                                       rr_remote_audio_config_t *config);
bool rr_remote_audio_config_set_trunk(rr_audio_route_addon_t *addon,
                                      const rr_remote_audio_config_t *config);
bool rr_remote_audio_offer_encode(const rr_remote_audio_offer_t *offer,
                                  char *out,size_t capacity);
bool rr_remote_audio_offer_parse(const char *wire,
                                 rr_remote_audio_offer_t *offer);
bool rr_remote_audio_offers_compatible(const rr_remote_audio_offer_t *local,
                                       const rr_remote_audio_offer_t *remote);
/* Payload bitrate only: 16-bit linear samples, excluding IP/TLS/WS and
 * codec/header overhead; both streams must be counted independently. */
unsigned rr_remote_audio_pcm_kbps(const rr_remote_audio_profile_t *profile);
/* Exact codec mapping to installed fwdsp pipeline IDs. A NULL result
 * means PCM passthrough (or audio OFF), requiring no codec worker.
 * These are pipeline IDs, not a capability grant or running session. */
const char *rr_remote_audio_fwdsp_codec_id(
                 const rr_remote_audio_profile_t *profile);
/* Both sites must agree before any implicit worker/media session can start;
 * there is never an unannounced resampling or codec fallback. */
/* Stable control-plane audio offer for an authenticated trunk probe.
 * ASCII CODEC,RATE,CHANNELS, at most 48 chars; never carries PCM.
 * A valid offer alone does not create a media stream or fwdsp worker. */
bool rr_remote_audio_profile_offer(const rr_remote_audio_profile_t *profile,
                                   char *out,size_t capacity);
bool rr_remote_audio_profile_parse_offer(const char *wire,
                                         rr_remote_audio_profile_t *out);
bool rr_remote_audio_profiles_compatible(
                 const rr_remote_audio_profile_t *local,
                 const rr_remote_audio_profile_t *remote);

bool rr_audio_route_message_trunk_config(const rr_audio_route_addon_t *node,
                                         rr_message_trunk_t *out,
                                         bool *output);
/* PCM ingress/egress ports appear only on a pair with a non-OFF
 * audio profile. Audio wire format is always S16LE at the selected
 * graph clock, even when the WAN codec is compressed inside fwdsp.
 * Never route PCM through the 4096-byte MESSAGE lane. */
bool rr_audio_route_remote_pcm_pin(const rr_audio_route_addon_t *node,
                                   const char *pin,bool output,
                                   uint32_t *signal,uint32_t *rate);
/* Lane-qualified PCM sockets for simultaneous LQ/HQ operation.
 * LQ pins are mono; HQ exposes L/R according to its selected channel count. */
bool rr_audio_route_remote_pcm_lane_pin(const rr_audio_route_addon_t *node,
                                        const char *pin,bool output,bool hq,
                                        uint32_t *signal,uint32_t *rate);
bool rr_audio_route_remote_pcm_lane_block_ready(
      const rr_audio_route_document_t *doc,const char *block_id,
      bool incoming,bool hq);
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
/* Check the ACTUAL saved block and its own local MESSAGE cable.
 * Prevent another block with the same peer+endpoint from authorizing it. */
/* A Remote Trunk Pair can be audio-only. Check the *actual* saved
 * PCM L/R cable for this block (not a same-peer sibling). Input is the
 * outbound media direction; output is the inbound media direction. */
bool rr_audio_route_remote_pcm_block_ready(
      const rr_audio_route_document_t *doc,const char *block_id,bool incoming);
bool rr_audio_route_message_block_ready(const rr_audio_route_document_t *doc,
     const char *block_id,bool incoming);
/* RPC trunks must be wired to a real Client/Service REQUEST or REPLY
 * socket, never a similarly named message label. This only validates
 * committed local graph intent, not peer identity or live authorization. */
bool rr_audio_route_message_rpc_block_ready(
   const rr_audio_route_document_t *doc,const char *trunk_id,bool incoming);
/* Pair readiness for the CONTROL handshake includes MESSAGE and
 * audio-only PCM cables. Media delivery still requires its own stream
 * authorization; never use this helper as a PTT or codec grant. */
bool rr_audio_route_trunk_peer_ready(const rr_audio_route_document_t *doc,
              const char *peer,const char *endpoint,bool incoming);
bool rr_audio_route_message_peer_ready(const rr_audio_route_document_t *doc,
      const char *authenticated_peer_uuid,const char *endpoint,
      bool incoming);
rr_audio_graph_t *rr_audio_route_document_message_graph(
                                      const rr_audio_route_document_t *doc);
#endif
