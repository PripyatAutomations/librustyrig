// SPDX-License-Identifier: GPL-2.0-only
/* Logical audio routing graph: control-plane model, no GTK or GStreamer. Runtime processing remains in fwdsp; graph mutation belongs to core.
 */
#ifndef LIBRUSTYRIG_AUDIO_GRAPH_H
#define LIBRUSTYRIG_AUDIO_GRAPH_H
#include <glib.h>
#include <librustyscript/signal.gate.h>
#include <stdbool.h>
#include <stdint.h>
typedef struct rr_audio_graph rr_audio_graph_t;
typedef enum { RR_AG_SOURCE, RR_AG_PROCESSOR, RR_AG_MIXER, RR_AG_SINK } rr_ag_node_type_t;
typedef enum { RR_AG_NORMAL = 0, RR_AG_BYPASS, RR_AG_CONTROL, RR_AG_NUMBER,
               RR_AG_TYPED } rr_ag_link_type_t;
/* Bounded event/message lane. This is a graph signal, not a network
 * authorization or an executable command. Host adapters authenticate and
 * authorize remote senders independently; message processing stays off the
 * real-time audio thread. Unlike PCM, MESSAGE has no sample rate. */
#define RR_AG_SIGNAL_MESSAGE 0x1001u
#define RR_AG_MESSAGE_MAX_BYTES 4096u
#define RR_AG_CHANNEL_LEFT 1u
#define RR_AG_CHANNEL_RIGHT 2u
#define RR_AG_CHANNEL_STEREO (RR_AG_CHANNEL_LEFT | RR_AG_CHANNEL_RIGHT)
typedef enum { RR_AG_STOPPED, RR_AG_STARTING, RR_AG_HEALTHY, RR_AG_FAILED } rr_ag_health_t;
/* Input multiplicity is declared by the consumer, not inferred from its ID.
 * SINGLE: one source for the entire input; PER_CHANNEL: one source per
 * channel; MIX: the runtime consumer can sum independent sources. */
typedef enum { RR_AG_INPUT_SINGLE, RR_AG_INPUT_PER_CHANNEL, RR_AG_INPUT_MIX } rr_ag_input_policy_t;
rr_audio_graph_t *rr_audio_graph_new(void);
bool rr_audio_graph_set_input_policy(rr_audio_graph_t *graph, const char *id, rr_ag_input_policy_t policy);
/* Optional typed PCM clocks on the shared graph. Zero means unspecified or
 * absent for the corresponding source/sink side. A processor is the only
 * node allowed to change sample rate. Once declared, every connected PCM
 * edge must match clocks. Multiple boundaries are valid when fixed-rate
 * processing requires them; the separate negotiation planner minimizes
 * unnecessary conversion. Failed changes leave the prior graph intact. */
bool rr_audio_graph_set_pcm_rates(rr_audio_graph_t *graph, const char *id, guint32 input_rate_hz, guint32 output_rate_hz);
void rr_audio_graph_free(rr_audio_graph_t *graph);
bool rr_audio_graph_add_node(rr_audio_graph_t *graph, const char *id, rr_ag_node_type_t type);
/* Atomically rename graph instance IDs; edges and typed socket references are
 * index-based, so no connection is lost. The caller must migrate external
 * saved profiles/scripts in the same larger application transaction. */
typedef struct { const char *from; const char *to; } rr_ag_node_rename_t;
bool rr_audio_graph_rename_nodes(rr_audio_graph_t *graph,
                                 const rr_ag_node_rename_t *renames, size_t count);

/* Headless, plugin-neutral typed connection model. Only explicit registered
 * sockets can be joined; NO signal is inferred from labels or node IDs.
 * The calling host remains responsible for activating DSP/hardware sinks. */
bool rr_audio_graph_port_register(rr_audio_graph_t *graph, const char *node,
                                  guint32 socket_id, guint32 signal_type,
                                  gboolean output, guint32 rate_hz,
                                  gboolean allow_mix);
bool rr_audio_graph_port_register_named(rr_audio_graph_t *graph, const char *node,
                                        guint32 socket_id, guint32 signal_type,
                                        gboolean output, guint32 rate_hz,
                                        gboolean allow_mix, const char *label);
/* Opt-in accepted-type contract for a module-declared polymorphic socket.
 * signal_type=0 (ANY) requires a nonempty concrete accepted_types mask.
 * Fixed registrations continue using the existing registration functions.
 * The selected signal_type on a wire is always concrete. MESSAGE is a
 * separate fixed event lane and is not a bit in this bounded mask. */
bool rr_audio_graph_port_register_accepted(rr_audio_graph_t *graph,
   const char *node, guint32 socket_id, guint32 accepted_types,
   gboolean output, guint32 rate_hz, gboolean allow_mix, const char *label);
/* The registry/provider supplies this exact headless contract. It is
 * copied into graph-owned socket metadata, never borrowed from a module. */
bool rr_audio_graph_port_register_contract(rr_audio_graph_t *graph,
   const char *node, guint32 socket_id,
   const rr_signal_port_contract_t *contract,
   guint32 rate_hz, gboolean allow_mix, const char *label);
/* Atomically register a module's complete, stable socket inventory.
 * All descriptors must validate and all socket IDs must be unique.
 * On failure the graph is untouched, including existing saved wires.
 * A host must pin the provider generation while enumerating descriptors;
 * graph registration copies IDs, labels and type contracts. */
typedef struct rr_block_pin_descriptor rr_block_pin_descriptor_t;
bool rr_audio_graph_port_register_batch(rr_audio_graph_t *graph,
   const char *node, const rr_block_pin_descriptor_t *pins, size_t count);
bool rr_audio_graph_port_connect_typed(rr_audio_graph_t *graph,
   const char *source, guint32 source_socket,
   const char *destination, guint32 destination_socket,
   guint32 requested_type, guint64 *wire_id);
bool rr_audio_graph_port_set_label(rr_audio_graph_t *graph, const char *node,
                                   guint32 socket_id, const char *label);
bool rr_audio_graph_port_connect(rr_audio_graph_t *graph,
                                 const char *source, guint32 source_socket,
                                 const char *destination, guint32 destination_socket,
                                 guint64 *wire_id);
bool rr_audio_graph_port_disconnect(rr_audio_graph_t *graph, guint64 wire_id);
/* Headless, synchronous typed signal fanout. Borrowed payload is valid only
 * for the callback; no implicit sample-rate conversion, DSP allocation,
 * TX/PTT permission or hardware access is performed here. A host's receive
 * callback MUST independently authorize a hardware/PTT sink. */
typedef gboolean (*rr_audio_graph_typed_receive_fn)(
   const char *destination, guint32 socket_id, guint32 signal_type,
   const void *payload, gsize bytes, void *user);
gsize rr_audio_graph_port_emit(const rr_audio_graph_t *graph,
                              const char *source, guint32 source_socket,
                              guint32 signal_type, const void *payload,
                              gsize bytes, rr_audio_graph_typed_receive_fn receive,
                              void *user);


bool rr_audio_graph_add_link(rr_audio_graph_t *graph, const char *src, const char *dst, rr_ag_link_type_t type);
bool rr_audio_graph_add_channel_link(rr_audio_graph_t *graph, const char *src, const char *dst, rr_ag_link_type_t type, unsigned channels);
/* Explicit source/destination pin masks; unlike legacy channel links the
 * output and input channel may differ (e.g. oscillator I -> LV2 R input). */
bool rr_audio_graph_add_port_link(rr_audio_graph_t *graph, const char *src, const char *dst, rr_ag_link_type_t type, unsigned source_channels,
                                  unsigned destination_channels);
/* Numeric control source -> typed input on an oscillator (0 Hz, 1 dB, 2 waveform). */
bool rr_audio_graph_add_numeric_link(rr_audio_graph_t *graph, const char *source, const char *oscillator, unsigned input);
bool rr_audio_graph_set_health(rr_audio_graph_t *graph, const char *id, rr_ag_health_t health);
bool rr_audio_graph_set_route(rr_audio_graph_t *graph, const char *id, char route);
/* Resolve a listener mix request into an existing, executable PCM bus.
 * 16 kHz sources requested on local.mix.rx.hq traverse local.mix.rx.lq -> local.resample.rx.hq ->
 * local.mix.rx.hq (the configured HQ output clock). There is currently no reverse
 * HQ-to-local.mix.rx.lq conversion; a NULL result means an unsupported route.
 * This only resolves listening buses, not TX transport or LV2 inputs. */
const char *rr_audio_graph_listen_bus(unsigned downstream_rate_hz, const char *requested_mixer);
/* Resolve one selected input; NULL means muted/no usable route. The BYPASS input is only selected when the normal source is FAILED, never mixed with it. */
const char *rr_audio_graph_input(const rr_audio_graph_t *graph, const char *dst);
/* Value-copy topology for frontends. Indices are local to each snapshot. */
/* Allow native sources, numeric controllers, modem/LV2 blocks and receiver
 * endpoints in the same graph; keep predictable bounded snapshot storage. */
#define RR_AUDIO_GRAPH_MAX_NODES 160
#define RR_AUDIO_GRAPH_MAX_LINKS 320
/* Typed ports are a distinct schema from the legacy L/R channel masks.
 * Socket IDs are module-local and stable across reorder/rename; signals are
 * RR_SIGNAL_* values from rustyscript/signal.gate.h. */
#define RR_AUDIO_GRAPH_MAX_TYPED_PORTS 512
#define RR_AUDIO_GRAPH_MAX_TYPED_PORTS_PER_NODE 32
#define RR_AUDIO_GRAPH_MAX_TYPED_WIRES 512
typedef struct {
   guint32 node, socket_id, signal_type, rate_hz;
   gboolean output;
   gboolean allow_mix;
   guint32 accepted_types; /* Bit N = RR_SIGNAL_* N, 0 for fixed ports.
                            * ANY ports require a nonzero declared mask. */
   guint32 role; /* RR_SIGNAL_ROLE_*; hardware PTT still requires host auth. */
   char label[48]; /* Presentation only; never used for connection identity. */
} rr_ag_view_port_t;
typedef struct {
   guint32 src, dst, source_socket, destination_socket, signal_type;
   guint64 wire_id;
} rr_ag_view_typed_wire_t;

#define RRCLIENT_AUDIO_GRAPH_RESULT "client.audio.graph.result"
typedef struct {
   char id[64];
   rr_ag_node_type_t type;
   rr_ag_input_policy_t input_policy;
   rr_ag_health_t health;
   char route;
   float input_gain_db[2]; /* Existing per-source L/R output trim */
   float port_gain_db[2];  /* Mixer L/R output or sink L/R input trim */
   char rig[96];           /* Display identity for an RX stream (site.rig), not its routing ID. */
   /* Source lineage metadata, captured on the client core thread for the
    * exact stream ID. The joined-room mapping confirms a receiver URL, not
    * the physical station or accuracy of its self-declared grid. Empty
    * fields explicitly mean unknown, not the client's default station. */
   char stream_profile[128], stream_room[128];
   char receiver_url[512], receiver_grid[16];
   gboolean receiver_room_confirmed;
   guint32 rate_hz;            /* Actual core PCM rate, or requested device rate. */
   guint32 downstream_rate_hz; /* 0 if no separately specified downstream clock. */
   guint8 channels;            /* 1 mono, 2 stereo, 0 not known. */
   guint8 sample_format;       /* rr_pcm_sample_format_t when known, 0 otherwise. */
   gboolean rate_requested;    /* rate_hz is configured/requested, not measured. */
   gboolean resampling;        /* A real converter is in this node's signal path. */
   gboolean pcm_output;        /* Core PCM hub output supports independent consumers. */
   gboolean read_only;         /* Never offer routing/gain edits for this node. */
   gboolean signal_valid;      /* Core-published scalar detector status. */
   float signal_level;         /* 0..1; no GTK access to live core state. */
   guint32 queued_ms;          /* Buffered PCM in the mix clock domain. */
   gboolean pcm_telemetry_valid; /* Runtime sampled, not a default zero. */
   gboolean queue_range_valid; /* Actual engine extrema since stream prime. */
   guint32 queue_min_ms, queue_max_ms;
   gboolean pcm_input_frames_known, pcm_output_frames_known;
   guint64 pcm_input_frames, pcm_output_frames;
   guint64 dropped_frames;     /* Overruns since source registration. */
   guint64 starvation_events;  /* Recovery/rebuffer events since registration. */
} rr_ag_view_node_t;
/* Process-local instrumentation of real PCM execution boundaries. Topology
 * and fanout alone are not evidence that a consumer processed a frame. */
void rr_audio_graph_pcm_account(const char *id, gboolean output, guint64 frames);
void rr_audio_graph_pcm_account_reset(const char *id);
/* Absolute engine lifetime totals replace incremental producer accounting. */
void rr_audio_graph_pcm_account_set(const char *id, guint64 input, guint64 output);
void rr_audio_graph_pcm_account_snapshot(rr_ag_view_node_t *node, const char *id);
/* Compact runtime-only observations, newest first, for remote monitoring.
 * Device keys use a SHA-256-derived namespace, not truncated URI text. */
typedef struct {
   char id[64];
   gboolean input_known, output_known;
   guint64 input_frames, output_frames;
   gboolean queue_known, queue_range_known;
   guint32 queued_ms, queue_min_ms, queue_max_ms;
   guint64 dropped_frames, starvation_events;
   gint64 observed_us;
} rr_ag_pcm_observation_t;
guint rr_audio_graph_pcm_account_list(rr_ag_pcm_observation_t *out, guint capacity);
/* The caller supplies a measured queue snapshot in its own clock domain. */
void rr_audio_graph_pcm_queue_account(const char *id, guint32 rate, guint64 queued,
   gboolean range_known, guint64 minimum, guint64 maximum, guint64 dropped, guint64 starvation);
void rr_audio_graph_pcm_device_key(const char *device, char key[64]);
/* Stable textual PCM pin identity. The graph stores a channel mask and
 * direction, never a fictitious stereo wire. Display captions may simply
 * say AUDIO; scripts and other frontends use e.g. local.mix.rx.lq/input.left.
 * Typed/plugin ports keep their separately registered socket IDs. */
static inline gboolean rr_audio_graph_pcm_port_address(
   const rr_ag_view_node_t *node,gboolean output,unsigned channel,
   char *address,gsize capacity) {
   if (!node || !address || !capacity || !node->id[0]) return FALSE;
   const char *side=NULL;
   if (node->channels==1) {
      if (channel!=RR_AG_CHANNEL_LEFT) return FALSE;
      side="mono";
   } else if (channel==RR_AG_CHANNEL_LEFT) {
      side="left";
   } else if (channel==RR_AG_CHANNEL_RIGHT) {
      side="right";
   } else {
      return FALSE;
   }
   int n=g_snprintf(address,capacity,"%s/%s.%s",node->id,
                    output?"output":"input",side);
   return n>0 && (gsize)n<capacity;
}
/* A PCM output is independent of the node's gain/route-edit permissions.
 * Producers set this when their output is delivered through the PCM hub. */
static inline bool rr_audio_graph_pcm_output(const rr_ag_view_node_t *node) {
   return node && node->pcm_output;
}
typedef struct {
   guint32 src, dst;
   rr_ag_link_type_t kind;
   guint8 channels;     /* source L=1, R=2; legacy accessor */
   guint8 src_channels; /* output pin channel mask */
   guint8 dst_channels; /* input pin channel mask */
   guint8 control_pin;  /* RR_AG_NUMBER: 0 frequency, 1 level, 2 waveform */
   gboolean inactive; /* Saved/display-only cable; never an executable PCM edge. */
} rr_ag_view_link_t;
typedef struct {
   guint32 node_count, link_count;
   rr_ag_view_node_t nodes[RR_AUDIO_GRAPH_MAX_NODES];
   rr_ag_view_link_t links[RR_AUDIO_GRAPH_MAX_LINKS];
   guint32 typed_port_count, typed_wire_count;
   rr_ag_view_port_t typed_ports[RR_AUDIO_GRAPH_MAX_TYPED_PORTS];
   rr_ag_view_typed_wire_t typed_wires[RR_AUDIO_GRAPH_MAX_TYPED_WIRES];
} rr_audio_graph_snapshot_t;
/* Read-only bounded graph traversal. The public routing.trace() scripting
 * API and decoded-image provenance consume the same topology semantics.
 * No GTK state, audio DSP objects, or routing mutations are involved. */
typedef struct {
   guint32 node, depth;
} rr_ag_trace_visit_t;
size_t rr_audio_graph_snapshot_walk(const rr_audio_graph_snapshot_t *snapshot, const char *start, bool upstream, unsigned max_depth, unsigned link_kind_mask,
                                    rr_ag_trace_visit_t *out, size_t capacity);
/* Find the nearest downstream PCM input that accepts a new source clock.
 * This intentionally follows INACTIVE saved PCM wires: a 16 kHz route
 * remains available as a template when an SDR switches to HQ.
 * Traversal is read-only; the host must validate channels, sample format,
 * permission, DSP availability and instantiate the route transactionally.
 * Typed PCM input ports take precedence over a node's legacy rate.
 * A zero required rate means unconstrained, not an implicit converter.
 * The result identifies the destination and its stable socket (zero for
 * legacy L/R inputs). No eligible target leaves result untouched. */
typedef struct {
   guint32 node, socket_id, depth;
   gboolean typed;
} rr_ag_pcm_candidate_t;
bool rr_audio_graph_snapshot_find_downstream_pcm(
   const rr_audio_graph_snapshot_t *snapshot, const char *source,
   guint32 rate_hz, rr_ag_pcm_candidate_t *result);
/* Candidate origin collection is bounded and pure (no network, GUI, or
 * graph mutation). Explicitly separates ambiguity from unknown boundaries. */
typedef enum { RR_AG_ORIGIN_UNKNOWN = 0, RR_AG_ORIGIN_SINGLE_CANDIDATE, RR_AG_ORIGIN_AMBIGUOUS } rr_ag_origin_status_t;
typedef struct {
   rr_ag_origin_status_t status;
   guint32 candidate_count, visited_nodes;
   gboolean unresolved_boundary;
   guint32 nodes[RR_AUDIO_GRAPH_MAX_NODES];
} rr_ag_origins_t;
/* Returns false for missing IDs, invalid snapshot bounds, or channel masks.
 * Inactive legacy cables are excluded; reachable PCM cycles are unresolved.
 * Node indices refer only to the supplied snapshot, never remote nodes.
 * Normal/bypass paths are candidates, not proof of actual PCM delivery.
 * The channel mask selects the initial legacy destination inputs; typed
 * wires carry socket identity rather than a legacy L/R mask. */
bool rr_audio_graph_snapshot_origins(const rr_audio_graph_snapshot_t *snapshot, const char *start, unsigned destination_channels, rr_ag_origins_t *result);
/* Read-only PCM clock negotiation for a candidate wiring topology.
 * A host supplies supported rates for each node; 0 means the single
 * measured/configured rate published in the snapshot. Flexible processors
 * may advertise several rates. Sources/sinks stay at their fixed clocks.
 * An existing explicitly configured converter stays explicit; the planner
 * inserts *suggested* boundary converters only on edges between domains.
 * This produces a plan, NOT running DSP or permission to modify routes.
 * Hosts should validate/instantiate it transactionally before activation. */
#define RR_AG_RATE_16K   (1u << 0)
#define RR_AG_RATE_441K  (1u << 1)
#define RR_AG_RATE_48K   (1u << 2)
typedef struct {
   guint32 node_count, link_count;
   guint32 node_rate_hz[RR_AUDIO_GRAPH_MAX_NODES];
   /* 0 = unchanged; otherwise SRC from the source node rate to
    * the destination node rate, across this original PCM link. */
   guint32 converter_input_hz[RR_AUDIO_GRAPH_MAX_LINKS];
   guint32 converter_output_hz[RR_AUDIO_GRAPH_MAX_LINKS];
   guint32 conversion_count;
} rr_ag_rate_plan_t;
bool rr_audio_graph_plan_rates(const rr_audio_graph_snapshot_t *topology,
                               const guint8 supported_rates[RR_AUDIO_GRAPH_MAX_NODES],
                               rr_ag_rate_plan_t *result);
/* Build a separate, validated topology including only the automatic SRC
 * stages genuinely required by the rate plan. No live DSP state is changed.
 * Stable converter IDs derive from endpoint identities, not link indices.
 * A host may construct/prewarm its DSP workers from this candidate and
 * publish only after every required worker is ready. */
bool rr_audio_graph_compile_rate_plan(const rr_audio_graph_snapshot_t *topology,
                                      const rr_ag_rate_plan_t *plan,
                                      rr_audio_graph_snapshot_t *compiled);
/* Two-phase runtime activation, shared by client and server.
 * PREPARE runs on the control thread: allocate replacement effect state and
 * FIR histories without modifying the executing graph. Processor callbacks
 * are mandatory when the selected clock changes. The returned transition
 * owns all staged objects until the host retires the old graph.
 * PUBLISH runs once at a quiescent audio-buffer boundary. The callback
 * MUST swap the entire ready execution plan atomically or return false
 * without making any changes. Never call it from the GTK draw callback.
 * A prepared snapshot is not proof that DSP has been activated. */
typedef struct rr_ag_rate_transition rr_ag_rate_transition_t;
typedef bool (*rr_ag_rate_prepare_processor_fn)(const rr_ag_view_node_t *original,
                                                const rr_ag_view_node_t *replacement,
                                                gpointer user, gpointer *prepared);
typedef void (*rr_ag_rate_release_processor_fn)(gpointer prepared, gpointer user);
typedef bool (*rr_ag_rate_publish_fn)(const rr_audio_graph_snapshot_t *compiled,
                                      const rr_ag_rate_transition_t *transition,
                                      gpointer user);
/* The caller owns one reference. A successful publication callback must
 * retain another reference for its executor before returning TRUE, then
 * release it only after every in-flight PCM callback has left that epoch.
 * A failed publication must not retain any new reference. This controls
 * lifetime, not quiescence: the host still performs the atomic swap. */
rr_ag_rate_transition_t *rr_audio_graph_rate_transition_ref(rr_ag_rate_transition_t *transition);
rr_ag_rate_transition_t *rr_audio_graph_rate_transition_prepare(
   const rr_audio_graph_snapshot_t *topology,
   const guint8 supported_rates[RR_AUDIO_GRAPH_MAX_NODES],
   rr_ag_rate_prepare_processor_fn prepare_processor,
   rr_ag_rate_release_processor_fn release_processor,
   gpointer user);
const rr_audio_graph_snapshot_t *rr_audio_graph_rate_transition_graph(
   const rr_ag_rate_transition_t *transition);
gpointer rr_audio_graph_rate_transition_processor(const rr_ag_rate_transition_t *transition, guint node_index);
/* Returns a borrowed rr_pcm_resampler_t* for executor-owned SRC nodes. */
gpointer rr_audio_graph_rate_transition_converter(const rr_ag_rate_transition_t *transition, guint node_index);
/* Execute a preallocated implicit SRC (S16, mono or interleaved stereo) in
 * the host's PCM callback. Capacity/producers are measured in frames.
 * No allocation occurs here; at most 2048 source frames per call. The host
 * must serialize access to each converter and route the produced PCM at
 * its advertised destination clock. A hidden UI node still runs DSP. */
bool rr_audio_graph_rate_transition_convert(rr_ag_rate_transition_t *transition,
                                              guint node_index,
                                              const int16_t *input, size_t frames,
                                              unsigned channels, int16_t *output,
                                              size_t capacity, size_t *produced);
bool rr_audio_graph_rate_transition_publish(rr_ag_rate_transition_t *transition,
                                             rr_ag_rate_publish_fn publish, gpointer user);
void rr_audio_graph_rate_transition_free(rr_ag_rate_transition_t *transition);
/* Use (1u<<RR_AG_NORMAL)|(1u<<RR_AG_BYPASS) for PCM provenance. */
bool rr_audio_graph_snapshot(const rr_audio_graph_t *graph, rr_audio_graph_snapshot_t *out);
/* Copy a validated PCM subgraph into one host-owned graph under a stable
 * namespace (e.g. a rig UUID). Transactional: failure leaves destination
 * unchanged. This enables one server graph to contain independent rig
 * chains, rather than one graph allocation per rig. Pages are UI-only. */
bool rr_audio_graph_append_pcm_snapshot(rr_audio_graph_t *graph, const rr_audio_graph_snapshot_t *source, const char *namespace_id);
guint rr_audio_graph_node_count(const rr_audio_graph_t *graph);
guint rr_audio_graph_link_count(const rr_audio_graph_t *graph);
#endif
