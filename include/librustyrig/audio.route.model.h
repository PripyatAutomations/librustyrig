// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_AUDIO_ROUTE_MODEL_H
#define LIBRUSTYRIG_AUDIO_ROUTE_MODEL_H
#include <stdbool.h>
#include <stddef.h>
#include <librustyrig/audio.graph.h>

/* Pure routing snapshot representation. Consumer retains ownership of state. */
typedef struct {
   bool remote_rx, serial_rx;
   unsigned remote_gain_percent, serial_gain_percent;
   /* Physical device capture and authorized decoded-talker playback.
    * A TX audio connection never grants PTT or a transmitter privilege. */
   bool capture_to_rx, tx_playback;
   /* HQ TX mixer -> rig-owned playback endpoint. Independent of remote
    * talker -> TX bus and of graph-owned shared physical sinks. */
   bool playback_to_device;
   /* Final 16 kHz modem input cable after the shared modem gain/bus.
    * This is distinct from the RX and decoded talker inputs to that bus. */
   bool modem_input_enabled;
   /* Authorized talker PTT -> backend control cable. A disconnected cable
    * can inhibit key-down; it can never originate a key-down request. */
   bool ptt_control_enabled;
   /* The two 16-kHz producers (rig capture and decoded transport) may
    * independently fan out to network, serial and hardware playback.
    * Capture monitor feeds the physical playback bus without keying PTT. */
   bool talkback_to_codec, talkback_to_serial, capture_monitor;
   /* Generic auxiliary PCM producer -> transport input. Modems are one
    * possible provider; this never grants a rig TX or PTT connection. */
   bool aux_to_transport;
   /* Independent 16 kHz auxiliary PCM -> HQ playback bus, never PTT. */
   bool aux_to_playback;
} rr_audio_route_state_t;
typedef enum {
   RR_AUDIO_ROUTE_SOURCE_CAPTURE = 0,
   RR_AUDIO_ROUTE_SOURCE_TRANSPORT = 1,
   RR_AUDIO_ROUTE_SOURCE_AUX_PCM = 2,
   RR_AUDIO_ROUTE_SOURCE_COUNT = 3
} rr_audio_route_source_t;
typedef enum {
   RR_AUDIO_ROUTE_SINK_TRANSPORT = 0,
   RR_AUDIO_ROUTE_SINK_AUX_PCM = 1, /* generic auxiliary PCM consumer */
   RR_AUDIO_ROUTE_SINK_PLAYBACK = 2,
   RR_AUDIO_ROUTE_SINK_COUNT = 3
} rr_audio_route_sink_t;
/* Legacy snapshot fields still address the auxiliary PCM branch.
 * These are aliases only; the core routing graph has no special modem
 * semantics, and serial bytes always use separate typed connections. */
#define RR_AUDIO_ROUTE_SINK_SERIAL RR_AUDIO_ROUTE_SINK_AUX_PCM
#define RR_AUDIO_ROUTE_SINK_MODEM_AUDIO RR_AUDIO_ROUTE_SINK_AUX_PCM
typedef struct {
   bool enabled[RR_AUDIO_ROUTE_SOURCE_COUNT][RR_AUDIO_ROUTE_SINK_COUNT];
   unsigned gain[RR_AUDIO_ROUTE_SINK_COUNT];
} rr_audio_route_matrix_t;
bool rr_audio_route_compile_matrix(const rr_audio_route_state_t *state, rr_audio_route_matrix_t *out);
bool rr_audio_route_matrix_connected(const rr_audio_route_matrix_t *plan, rr_audio_route_source_t from, rr_audio_route_sink_t to);
/* Version-6 development routing: one executable policy per rig plus
 * independent physical sound-card nodes and per-channel PCM cables. */
#define RR_AUDIO_ROUTE_MAX_RIGS 128u
#define RR_AUDIO_ROUTE_RIG_BLOCKS 12u
typedef struct {
   char uuid[64];
   /* Empty inherits the rig's configured device; "default" selects
    * the server Pulse/PipeWire default, otherwise use a discovered name. */
   char capture_device[256], playback_device[256];
   /* Imported explicit fwdsp pipeline references, owned by the graph after
    * first-boot conversion. These do not claim a hardware sound card. */
   char source_endpoint[256], sink_endpoint[256];
   /* An explicitly provisioned new rig gets internal transport cables,
    * but physical capture/playback remain unwired until selected. */
   /* 0 = inherit existing capture; 1 = stereo left; 2 = stereo right.
    * The two explicit choices share one physical fwdsp capture worker. */
   unsigned capture_channel;
   /* Optional native speaker lane assignment; 0=inherited rig config.
    * Layout and physical pins are zero-based and persist in snapshot v6. */
   unsigned playback_channels, playback_left_channel, playback_right_channel;
   rr_audio_route_state_t state;
   bool rtp_enabled; /* Server-owned per-rig RX/TX transport permission; default true. */
   double x[RR_AUDIO_ROUTE_RIG_BLOCKS], y[RR_AUDIO_ROUTE_RIG_BLOCKS];
   bool placed[RR_AUDIO_ROUTE_RIG_BLOCKS];
   /* Explicit read-only VFO observations feeding this backend's inputs.
    * No implicit TX/PTT wiring or control permissions are inferred. */
   char frequency_source_rig[64], mode_source_rig[64];
   char key_source[80]; /* Logical Boolean KEY, never PTT authority. */
} rr_audio_route_rig_t;
/* Common client/server device selection model. Lists are semicolon-delimited,
 * owned by the caller and may have any number of unique endpoints. The
 * primary entries retain their compatibility device/worker identities. */
typedef struct {
   char *name;
   bool capture, primary;
} rr_audio_route_device_selection_t;
/* Returns GPtrArray of rr_audio_route_device_selection_t*, with owned
 * elements; use g_ptr_array_unref(). No fixed sound-card count. */
GPtrArray *rr_audio_route_devices_collect(const char *captures, const char *playbacks, const char *primary_capture, const char *primary_playback);
/* Stable profile setting key derived from the Pulse card name, not its
 * ephemeral card index. Caller frees the returned string. */
char *rr_audio_route_card_profile_key(const char *card_name);
#define RR_AUDIO_ROUTE_MAX_MODEMS 64u
typedef struct {
   char rig_uuid[64], name[96];
   bool network, playback;
   bool hq_input; /* Explicit native-rate RX cable for APRS9600; no TX. */
   /* Position-only entries continue inheriting the rig's live PCM policy. */
   bool inherit_routing;
   double x, y;
   bool placed;
} rr_audio_route_modem_t;
/* Independent physical output nodes in the server/client routing document.
 * A node is a selected Pulse/PipeWire sink, not a transport or rig.
 * Source edges refer to one rig's HQ mixer L/R lane. No implicit PTT. */
#define RR_AUDIO_ROUTE_MAX_SINKS 32u
#define RR_AUDIO_ROUTE_MAX_SINK_EDGES 256u
typedef struct {
   char name[256];
   unsigned sample_rate_hz; /* 44100 / 48000 */
   unsigned channels;       /* 2,4,6,8 physical lanes */
   double x, y;
} rr_audio_route_sink_node_t;
typedef struct {
   char rig_uuid[64];
   unsigned source_channel; /* Existing HQ mixer L/R = 0/1 */
   unsigned sink_index;     /* Stable index into document sinks */
   unsigned sink_channel;   /* Physical channel index */
   unsigned gain_percent;   /* 0..200 */
} rr_audio_route_sink_edge_t;
/* Standalone physical capture sources. Keep existing sink and rig fields
 * unmodified so v5 snapshots remain valid when no capture nodes are present.
 * An explicit cable feeds one HQ RX mixer channel; no TX/PTT implication. */
#define RR_AUDIO_ROUTE_MAX_VIRTUAL_DEVICES 16u
#define RR_AUDIO_ROUTE_MAX_CAPTURES 64u
#define RR_AUDIO_ROUTE_MAX_CAPTURE_EDGES 256u
typedef struct {
   char name[256];          /* Input PCM device; empty for output-only card */
   unsigned sample_rate_hz; /* 44100/48000 input, 0 when input disabled */
   unsigned channels;       /* 0/1/2 input channels */
   unsigned sink_ref;       /* 1-based optional backing output sink index */
   unsigned virtual_slot;   /* 0=existing physical card, N+1=owned virtual DSP N */
   double x, y;
   /* Optional generator-only settings: level, frequency, second frequency,
    * sweep end, sweep duration. Absent means legacy generator defaults. */
   bool generator_configured;
   double generator_params[5];
} rr_audio_route_capture_node_t;
/* The capture array is the unified physical card block inventory. Each
 * source has optional capture pins and/or sink_ref's playback pins;
 * existing sink arrays remain execution data for backwards compatibility. */
typedef struct {
   unsigned capture_index;  /* Stable document index */
   unsigned source_channel; /* Hardware channel 0/1 */
   char rig_uuid[64];       /* Destination rig HQ RX mixer */
   unsigned target_channel; /* HQ mixer L/R */
   unsigned gain_percent;   /* 0..200 */
} rr_audio_route_capture_edge_t;
#define RR_AUDIO_ROUTE_MAX_SDR_SLICES 64u
#define RR_AUDIO_ROUTE_SDR_BLOCKS 4u
typedef struct {
   char name[64]; /* e.g. sdr0.slice0; no rig UUID */
   bool edges[3]; /* source→mix, mix→codec, codec→transport */
   double x[RR_AUDIO_ROUTE_SDR_BLOCKS], y[RR_AUDIO_ROUTE_SDR_BLOCKS];
   bool placed[RR_AUDIO_ROUTE_SDR_BLOCKS];
   /* Explicit RX-only VFO_OUT -> FREQ_IN connection; never grants PTT. */
   char frequency_source_rig[64];
   char mode_source_rig[64];
} rr_audio_route_sdr_t;
/* Server-owned visual page metadata. Execution remains one continuous
 * graph; page membership never grants a physical routing privilege. */
#define RR_AUDIO_ROUTE_MAX_PAGES 64u
#define RR_AUDIO_ROUTE_MAX_PAGE_BLOCKS 512u
/* Backend domain belongs to the page, not to its display name. Existing
 * routing pages deserialize as ROUTING. Specialized pages cannot receive
 * ordinary routing primitives. */
typedef enum {
   RR_AUDIO_PAGE_ROUTING = 0,
   RR_AUDIO_PAGE_GSTREAMER = 1,
   RR_AUDIO_PAGE_GNURADIO = 2,
   RR_AUDIO_PAGE_LV2 = 3
} rr_audio_page_type_t;
typedef struct {
   unsigned id;
   char title[80], description[256];
   rr_audio_page_type_t type;
} rr_audio_route_page_t;
typedef struct {
   char block_id[128];
   unsigned page_id;
} rr_audio_route_page_block_t;
/* A trunk pair is visual graph topology; successful second-end wiring
 * resolves to an existing validated route policy. No extra DSP channel. */
#define RR_AUDIO_ROUTE_MAX_TRUNKS 32u
/* Compound face controls are references to existing provider identities. */
#define RR_AUDIO_ROUTE_COMPOUND_MAX_CONTROLS 16u
typedef struct {
   char id[128], label[128];
   unsigned kind; /* knob, slider, toggle, meter, LED, text: 0..5 */
   double x, y;
} rr_audio_route_face_control_t;
#define RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS 31u
typedef struct {
   unsigned type, role;
   unsigned direction; /* 0 spare, 1 A>B, 2 B>A */
   char source[128], destination[128];
   unsigned source_pin, destination_pin;
} rr_audio_route_trunk_circuit_t;
typedef struct {
   char id[64];
   char label[96]; /* Shared visible/scriptable tape label on both ends. */
   unsigned page[2]; /* A and B may move independently */
   double x[2], y[2];
   unsigned circuits;
   rr_audio_route_trunk_circuit_t channel[RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS];
   /* 0=ordinary paired trunk, 1=N inputs to one output,
    * 2=one input to N outputs. 0 selection means Off.
    * A/B page ownership and stable channel identities never change. */
   unsigned switch_mode, switch_selected;
   /* One shared CV owner: either face may expose SELECT, but only one
    * source may drive it. Empty source leaves dropdown/scripts in control.
    * PCM rate is pinned by the first known connected PCM endpoint. */
   char switch_cv_source[128];
   unsigned switch_cv_pin, switch_cv_face;
   unsigned switch_rate_hz;
   /* Exactly one common PCM terminal shared by all numbered circuits.
    * Input selector: common sink; output selector: common source.
    * Face defaults: input=B, output=A; may be reversed without changing
    * circuit numbers. The source/destination in each channel retains
    * its ordinary stable resolved endpoint identity. */
   char switch_common_node[128];
   unsigned switch_common_pin, switch_common_face;
   unsigned compound_page;  /* 0=ordinary trunk, else B-side child page ID */
   unsigned compound_shape; /* outer A-side silhouette, 0..11 */
   unsigned face_control_count;
   rr_audio_route_face_control_t face_controls[RR_AUDIO_ROUTE_COMPOUND_MAX_CONTROLS];
} rr_audio_route_trunk_t;
/* Independent named detector instances. The current server executor accepts
 * an explicit rig RX pre-gain 16 kHz bus binding. Empty source means
 * disconnected; it is never a wildcard or implicit PTT connection. */
#define RR_AUDIO_ROUTE_MAX_TONES 16u
/* Stable executable bus identifiers; zero retains the original RX tap.
 * These are producer endpoints, not a UI slot index or a pin caption. */
typedef enum {
   RR_AUDIO_TONE_RX_16 = 0,
   RR_AUDIO_TONE_RX_HQ,
   RR_AUDIO_TONE_NETWORK_16,
   RR_AUDIO_TONE_AUX_16,
   RR_AUDIO_TONE_TX_HQ,
   RR_AUDIO_TONE_BUS_COUNT
} rr_audio_tone_bus_t;
const char *rr_audio_tone_bus_name(rr_audio_tone_bus_t bus);
bool rr_audio_tone_bus_parse(const char *name, rr_audio_tone_bus_t *bus);
typedef struct {
   char id[64], source_rig[64];
   float frequency_hz, threshold_dbfs, tolerance_hz, purity;
   rr_audio_tone_bus_t source_bus;
   double x, y;
} rr_audio_route_tone_t;
bool rr_audio_route_tone_valid(const rr_audio_route_tone_t *tone);
/* Add-on nodes are inert unless their implementation is loaded and authorized.
 * Opaque UTF-8 state is preserved verbatim across revisioned snapshots. */
#define RR_AUDIO_ROUTE_MAX_ADDONS 64u
typedef struct {
   char id[96];          /* Stable, unique graph instance identifier */
   char plugin_id[192];  /* Implementation ID, never a display label */
   char state[2048];     /* Opaque serialized configuration */
   char label[96];       /* Per-placement display label; empty = default */
   double x, y;
} rr_audio_route_addon_t;
/* Native server PCM switches are graph-owned add-ons, not plugin workers.
 * I: 8 selectable PCM inputs -> one output.
 * O: one PCM input -> 8 selectable outputs.
 * State is a strict "I:16000:1" or "O:48000:0" tuple.
 * Slot 0 is Off; 1..8 are persistent channel identities. */
/* Native CV processors and explicit script-driven CV sources. This is
 * data-plane graph wiring, not a PTT privilege or a PCM transport. */
#define RR_AUDIO_ROUTE_SLEW_PLUGIN "control:slew"
#define RR_AUDIO_ROUTE_CV_SOURCE_PLUGIN "control:cv-source"
bool rr_audio_route_slew_config(const rr_audio_route_addon_t *node,
                                double *rise_ms,double *fall_ms);
bool rr_audio_route_cv_pin(const rr_audio_route_addon_t *node,
                           const char *pin,bool output,
                           uint32_t *signal,uint32_t *rate);
#define RR_AUDIO_ROUTE_SWITCH_PLUGIN "rustyrig.audio.switch"
#define RR_AUDIO_ROUTE_SWITCH_CHANNELS 8u
bool rr_audio_route_switch_config(const rr_audio_route_addon_t *node,
                                  char *direction, unsigned *rate,
                                  unsigned *selected);
bool rr_audio_route_switch_select(rr_audio_route_addon_t *node, unsigned selected);
bool rr_audio_route_switch_pin(const rr_audio_route_addon_t *node,
                               const char *pin, bool output,
                               unsigned *rate, bool *control);

/* Exact public IC-pin connections, independent of backend (gst/gr/lv2).
 * This is graph intent, not worker activation or TX/PTT authorization.
 * A native endpoint is resolved by its owning host at activation time. */
#define RR_AUDIO_ROUTE_MAX_IC_LINKS 128u
typedef struct {
   char source[96], source_pin[96];
   char target[96], target_pin[96];
} rr_audio_route_ic_link_t;
typedef struct {
   rr_audio_route_state_t defaults;
   unsigned addon_count;
   rr_audio_route_addon_t addons[RR_AUDIO_ROUTE_MAX_ADDONS];
   unsigned tone_count;
   rr_audio_route_tone_t tones[RR_AUDIO_ROUTE_MAX_TONES];
   unsigned trunk_count;
   rr_audio_route_trunk_t trunks[RR_AUDIO_ROUTE_MAX_TRUNKS];
   unsigned page_count, next_page_id, page_block_count;
   rr_audio_route_page_t pages[RR_AUDIO_ROUTE_MAX_PAGES];
   rr_audio_route_page_block_t page_blocks[RR_AUDIO_ROUTE_MAX_PAGE_BLOCKS];
   unsigned sdr_count;
   rr_audio_route_sdr_t sdrs[RR_AUDIO_ROUTE_MAX_SDR_SLICES];
   unsigned rig_count;
   rr_audio_route_rig_t rigs[RR_AUDIO_ROUTE_MAX_RIGS];
   /* Optional per-worker source routing overrides. When absent, the
    * ordinary per-rig aux route policy remains authoritative. */
   unsigned modem_count;
   rr_audio_route_modem_t modems[RR_AUDIO_ROUTE_MAX_MODEMS];
   unsigned sink_count, sink_edge_count;
   rr_audio_route_sink_node_t sinks[RR_AUDIO_ROUTE_MAX_SINKS];
   rr_audio_route_sink_edge_t sink_edges[RR_AUDIO_ROUTE_MAX_SINK_EDGES];
   unsigned capture_count, capture_edge_count;
   rr_audio_route_capture_node_t captures[RR_AUDIO_ROUTE_MAX_CAPTURES];
   rr_audio_route_capture_edge_t capture_edges[RR_AUDIO_ROUTE_MAX_CAPTURE_EDGES];
   /* Owner-scoped, versioned compound definition catalog (plain escaped
    * GKeyFile, not base64). Saved and activated with this routing revision.
    * The host's sink/PTT authorization is unchanged by these definitions. */
#define RR_AUDIO_ROUTE_COMPOUND_TEXT_MAX 65536u
   char compound_catalog[RR_AUDIO_ROUTE_COMPOUND_TEXT_MAX];
   unsigned ic_link_count;
   rr_audio_route_ic_link_t ic_links[RR_AUDIO_ROUTE_MAX_IC_LINKS];
} rr_audio_route_document_t;
/* Name is the serial/PCM worker name, not its display label or an fd.
 * This never conveys permission for PTT or physical rig transmission. */
rr_audio_route_sdr_t *rr_audio_route_document_sdr(rr_audio_route_document_t *doc, const char *name, bool create);
bool rr_audio_route_document_sdr_edge(const rr_audio_route_document_t *doc, const char *name, unsigned edge);
rr_audio_route_modem_t *rr_audio_route_document_modem(rr_audio_route_document_t *doc, const char *rig_uuid, const char *name, bool create);
void rr_audio_route_document_modem_state(const rr_audio_route_document_t *doc, const char *rig_uuid, const char *name, bool *network, bool *playback);
bool rr_audio_route_document_modem_hq_input(const rr_audio_route_document_t *doc, const char *rig_uuid, const char *name);
void rr_audio_route_document_init(rr_audio_route_document_t *doc);
/* Validate and stage an entire compound definition catalog atomically.
 * Empty text clears definitions. A successful edit is still a draft until
 * the ordinary authenticated, revisioned server graph APPLY succeeds. */
bool rr_audio_route_document_compounds_put(rr_audio_route_document_t *doc,
   const char *serialized, char *error, size_t error_capacity);
const char *rr_audio_route_document_compounds(const rr_audio_route_document_t *doc);
bool rr_audio_route_document_addon_put(rr_audio_route_document_t *doc,
   const rr_audio_route_addon_t *node);
bool rr_audio_route_document_addon_remove(rr_audio_route_document_t *doc, const char *id);
bool rr_audio_route_compound_instance_set_label(rr_audio_route_document_t *doc,
   const char *instance_id,const char *label);
/* A link has at least one published IC endpoint. IC pin direction/type/rate
 * is verified against the catalog; native endpoints remain inert until
 * their owning graph host validates their exact registered sockets. */
bool rr_audio_route_document_ic_link_put(rr_audio_route_document_t *doc,
   const rr_audio_route_ic_link_t *link, char *error, size_t capacity);
bool rr_audio_route_document_ic_link_remove(rr_audio_route_document_t *doc,
   const rr_audio_route_ic_link_t *link);
/* TCI media is carried by the same serialized, revisioned native graph
 * cables as IC inputs. These accessors never invent a capture route. */
bool rr_audio_route_document_tci_rx_channel(const rr_audio_route_document_t *doc,
                                            const char *rig_uuid,unsigned channel);
bool rr_audio_route_document_tci_tx_channel(const rr_audio_route_document_t *doc,
                                            const char *rig_uuid,unsigned channel);
/* Native IQ source connected to this rig's RF waterfall processor. */
bool rr_audio_route_document_tci_waterfall(const rr_audio_route_document_t *doc,
                                           const char *rig_uuid);
/* Any explicit typed consumer of the native TCI IQ source, not merely the
 * waterfall block. IQ never becomes PCM without a downstream DSP block. */
bool rr_audio_route_document_tci_iq_connected(const rr_audio_route_document_t *doc,
                                               const char *rig_uuid);
/* Reusable IC block: one published definition, one distinct graph-instance
 * identity per placement. This stages an inert node only; the authorized
 * backend supervisor must activate a validated subprocess explicitly. */
/* Shared, exact built-in GStreamer codec launch templates. Names match
 * [pipelines] config keys (opus.rx, oggv.tx, flac.rx, etc.). Templates
 * are inert reference text until explicitly instantiated and wired;
 * file-configured overrides remain authoritative for headless fwdsp. */
typedef struct {
   const char *name;
   const char *launch;
} rr_audio_codec_template_t;
size_t rr_audio_codec_default_count(void);
bool rr_audio_codec_default_at(size_t index, rr_audio_codec_template_t *out);
/* Host-local GStreamer inventory is a versioned fwdsp subprocess snapshot.
 * Caller owns the returned key file; no GStreamer is loaded in the host.
 * Groups factory:<id> contain metadata and padN string lists.
 * A NULL return sets error; there is no in-process fallback. */
GKeyFile *rr_audio_gst_catalog_snapshot(GError **error);
/* Parse launch text in a stopped, one-shot fwdsp worker; return versioned
 * graph and LV2 property JSON, g_free-owned. No live pipeline is modified. */
gchar *rr_audio_gst_pipeline_inspect(const char *launch, GError **error);
/* Nonblocking metadata lookup. A miss queues a bounded worker request;
 * pending is TRUE until ready. Returned JSON is g_free-owned. */
gchar *rr_audio_gst_pipeline_inspect_cached(const char *launch, gboolean *pending);
/* Both hosts use identical metadata. Callback strings are borrowed. */
typedef struct {
   const char *factory, *klass, *description, *plugin;
} rr_audio_gst_factory_info_t;
typedef bool (*rr_audio_gst_factory_visit_fn)(
   const rr_audio_gst_factory_info_t *info, void *user);
size_t rr_audio_gst_factory_foreach(rr_audio_gst_factory_visit_fn visit,void *user);
/* Host-native GStreamer pad templates, queried without starting a worker
 * or linking libgstreamer into the core. REQUEST templates (e.g. src_%u)
 * are metadata: each concrete pad must be explicitly instantiated/wired.
 * type=3 means audio/x-raw or unconstrained Gst caps on an audio page.
 * Pads with non-PCM caps are deliberately not misidentified as audio. */
typedef struct {
   const char *name_template;
   uint32_t signal_type;
   bool output, request;
} rr_audio_gst_pad_info_t;
typedef bool (*rr_audio_gst_pad_visit_fn)(
   const rr_audio_gst_pad_info_t *info,void *user);
size_t rr_audio_gst_pad_foreach(const char *factory,
   rr_audio_gst_pad_visit_fn visit,void *user);
/* GNU Radio Companion block definitions are read from the installed GRC
 * YAML registry. This is metadata-only discovery; it does not import Python
 * modules or instantiate GNU Radio flowgraphs. Both hosts use this contract. */
typedef struct {
   const char *id, *label, *category, *filename;
} rr_audio_gr_block_info_t;
typedef bool (*rr_audio_gr_block_visit_fn)(
   const rr_audio_gr_block_info_t *info,void *user);
size_t rr_audio_gr_block_foreach(rr_audio_gr_block_visit_fn visit,void *user);
/* Read declared GRC YAML input/output ports without importing Python.
 * Only statically typed stream endpoints are emitted; unresolved template
 * expressions and dynamic multiplicity are not silently converted. */
typedef struct {
   const char *id;
   uint32_t signal_type; /* 7 complex/IQ, 8 real sample stream */
   bool output;
} rr_audio_gr_port_info_t;
typedef bool (*rr_audio_gr_port_visit_fn)(
   const rr_audio_gr_port_info_t *info,void *user);
size_t rr_audio_gr_port_foreach(const char *filename,
   rr_audio_gr_port_visit_fn visit,void *user);
#define RR_AUDIO_ROUTE_IC_PLUGIN "rr-core:compound"
bool rr_audio_route_compound_instance_add(rr_audio_route_document_t *doc,
   const char *definition_id, unsigned parent_page, double x, double y,
   char *instance_id, size_t instance_capacity,
   char *error, size_t error_capacity);
const char *rr_audio_route_compound_instance_definition(
   const rr_audio_route_addon_t *node);

bool rr_audio_route_tone_remove(rr_audio_route_document_t *doc, unsigned index);
bool rr_audio_route_key_source_valid(const rr_audio_route_document_t *doc, const char *source);
/* Server page IDs survive save/reload. Legacy nodes are on Page 1. */
bool rr_audio_route_page_add(rr_audio_route_document_t *doc, const char *title, const char *description, unsigned *id);
/* Delete a non-default page only when empty, unless explicitly allowed
 * to delete supported independent soundcard blocks and self-contained
 * trunks. Rig-owned blocks, remote workers and cross-page trunks are
 * protected; the operation validates a cloned document atomically. */
bool rr_audio_route_page_remove(rr_audio_route_document_t *doc, unsigned id, bool delete_blocks);
bool rr_audio_route_page_update(rr_audio_route_document_t *doc, unsigned id, const char *title, const char *description);
unsigned rr_audio_route_page_of(const rr_audio_route_document_t *doc, const char *block_id);
bool rr_audio_route_page_move(rr_audio_route_document_t *doc, const char *block_id, unsigned page_id);
bool rr_audio_route_page_valid(const rr_audio_route_document_t *doc, unsigned page_id);
bool rr_audio_route_pages_reorder(rr_audio_route_document_t *doc, const unsigned *ids, size_t count);
/* Trunks are created A+B on the same page. Moving either end does not
 * move the peer. Pin P(n+1) is always an unbound spare, capped at 31 active. */
bool rr_audio_route_trunk_add(rr_audio_route_document_t *doc, unsigned page, double x, double y, unsigned *index);
bool rr_audio_route_trunk_move(rr_audio_route_document_t *doc, unsigned index, unsigned end, unsigned page);
bool rr_audio_route_trunk_remove(rr_audio_route_document_t *doc, unsigned index);
/* Pair-wide description; edits are graph metadata and never change PCM flow. */
bool rr_audio_route_trunk_set_label(rr_audio_route_document_t *doc, unsigned index, const char *label);
/* Switches reuse the trunk's serialized circuits; changing selection never
 * mutates an existing connection, end ownership or pin identity. */
bool rr_audio_route_trunk_select(rr_audio_route_document_t *doc, unsigned index,
                                  unsigned mode, unsigned selected);
/* Map a control voltage to the pair's shared SELECT value. Invalid
 * voltages are rejected; positions past the available sockets mean Off. */
bool rr_audio_route_trunk_select_cv(rr_audio_route_document_t *doc,
                                   unsigned index, double volts);
bool rr_audio_route_trunk_circuit_active(const rr_audio_route_trunk_t *trunk,
                                         unsigned circuit);
/* Evaluate a resolved, saved PCM terminal-to-terminal cable. Ordinary
 * trunks are transparent; selector circuits gate their matching route.
 * An unrelated direct graph cable is not affected. */
bool rr_audio_route_trunk_pcm_link_active(const rr_audio_route_document_t *doc,
   const char *source, unsigned source_pin,
   const char *destination, unsigned destination_pin);
bool rr_audio_route_compound_page(rr_audio_route_document_t *doc,
   unsigned parent_page, const char *name,
   const char *const *block_ids, size_t block_count,
   double x, double y, unsigned *child_page, unsigned *trunk_index,
   char *error, size_t error_capacity);
/* Safely unwrap an unused server IC interface. The inside page remains a
 * normal page with its blocks; external connections or live references must
 * be resolved explicitly first. This operation never silently deletes ICs. */
/* Count and describe references before an IC interface is removed.
 * The text lists affected placements/pages and nested definitions. */
typedef struct {
   unsigned instances, wires, nested_definitions, interface_circuits;
} rr_audio_route_ic_references_t;
bool rr_audio_route_compound_references(const rr_audio_route_document_t *doc,
   unsigned inside_page, rr_audio_route_ic_references_t *out,
   char *details, size_t details_capacity);
/* Opt-in removal of all direct placed instances of page.<inside_page>,
 * including their explicit IC links and placement records. The inside
 * schematic stays intact. Nested definition dependencies and connected
 * legacy trunk circuits are never silently destroyed. All-or-nothing. */
bool rr_audio_route_compound_unwrap_page_with_instances(
   rr_audio_route_document_t *doc,unsigned inside_page,
   bool remove_instances,char *error,size_t error_capacity);
bool rr_audio_route_compound_unwrap_page(rr_audio_route_document_t *doc,
   unsigned inside_page, char *error, size_t error_capacity);
bool rr_audio_route_compound_shape_set(rr_audio_route_document_t *doc,
   unsigned trunk_index, unsigned shape);
bool rr_audio_route_compound_control_put(rr_audio_route_document_t *doc,
   unsigned trunk_index, const rr_audio_route_face_control_t *control);
bool rr_audio_route_compound_control_remove(rr_audio_route_document_t *doc,
   unsigned trunk_index, const char *id);
rr_audio_route_rig_t *rr_audio_route_document_ensure(rr_audio_route_document_t *doc, const char *rig_uuid);
/* Remove the rig and every dependent route, keeping shared physical cards. */
bool rr_audio_route_document_remove_rig(rr_audio_route_document_t *doc, const char *uuid, const char *alias);
/* Provision the complete initial RX, TX and authorized-PTT chain for a
 * NEW rig in the one server-wide document. The rig gets its own page for
 * organization; pages never partition the executable graph. This is
 * transactional and idempotent (existing rigs are not moved or rewired).
 * Runtime device selection stays explicit and cannot key a transmitter. */
bool rr_audio_route_document_provision_rig_on_page(rr_audio_route_document_t *doc, const char *rig_uuid, const char *alias, unsigned requested_page, unsigned *page_id);
bool rr_audio_route_document_provision_rig(rr_audio_route_document_t *doc, const char *rig_uuid, const char *alias, unsigned *page_id);
/* Add a self-owned exported virtual PCM pair; no default TX/PTT links.
 * The host prefix is rrserver or rrclient, never a remote peer's device
 * catalog. Returns the stable 0-based slot and capture block index. */
bool rr_audio_route_document_add_virtual_sound(rr_audio_route_document_t *doc, const char *host,
                                               unsigned *slot, unsigned *capture_index);
rr_audio_route_state_t rr_audio_route_document_state(const rr_audio_route_document_t *doc, const char *rig_uuid);
bool rr_audio_route_document_parse(const char *text, rr_audio_route_document_t *out, char *error, size_t error_size);
char *rr_audio_route_document_format(const rr_audio_route_document_t *doc);
typedef enum { RR_AUDIO_ROUTE_PORT_PCM, RR_AUDIO_ROUTE_PORT_NUMBER, RR_AUDIO_ROUTE_PORT_BOOLEAN } rr_audio_route_signal_t;
/* A zero multiplicity on an output means unlimited tee/fan-out.
 * Inputs currently use a positive value for maximum attached producers. */
#define RR_AUDIO_ROUTE_FANOUT_UNLIMITED 0u
typedef struct {
   const char *block_id, *kind, *pin_id, *unit;
   rr_audio_route_signal_t signal;
   bool output;
   unsigned multiplicity, rate_hz;
   bool has_range;
   double minimum, maximum, current;
   bool current_valid;
} rr_audio_route_port_descriptor_t;
const char *rr_audio_route_default(void);
unsigned rr_audio_route_port_count(void);
bool rr_audio_route_port_at(unsigned index, const rr_audio_route_state_t *state, rr_audio_route_port_descriptor_t *out);
/* A rig exists on the server, never inside a normal local client graph.
 * These are descriptive capabilities; only explicitly wired PCM routes run.
 * The host supplies stable rig UUID/alias and configured endpoint presence. */
/* The rig patchbay block itself is control-only. PCM lives on codec,
 * mixer and generic device blocks. Keep the legacy capability inventory
 * below for wire-protocol compatibility with existing administrators. */
#define RR_AUDIO_ROUTE_RIG_KEY_PORT 6u
unsigned rr_audio_route_rig_control_port_count(void);
unsigned rr_audio_route_rig_port_count(bool has_rx, bool has_tx);
bool rr_audio_route_rig_port_at(const char *rig_id, unsigned index, bool has_rx, bool has_tx, rr_audio_route_port_descriptor_t *out);
/* The endpoint host supplies the actual 44.1/48 kHz sound-card rate. */
bool rr_audio_route_rig_port_at_rate(const char *rig_id, unsigned index, bool has_rx, bool has_tx, unsigned hq_rate, rr_audio_route_port_descriptor_t *out);
/* A server rig owns two logical codec fan-out blocks. They represent the
 * existing fwdsp channel workers, not additional codec instances or devices.
 * encode=true: PCM input -> negotiated remote encoders.
 * encode=false: authorized decoded talker PCM -> graph output.
 * block_id is caller-owned stable storage, e.g. "<rig UUID>.tx.codec". */
/* Stable codec block identity shared by the editor and server PCM adapters.
 * The rig UUID is the identity; its alias is presentation only. */
/* The same logical fwdsp transport endpoint the client calls
 * tx.transport: one named block with PCM input to negotiated encoder
 * fan-out and PCM output from the authorized decoder fan-in. The
 * server still owns channel subscriptions and PTT authorization.
 * The historical .tx.codec/.rx.codec names remain accepted for compatibility. */
/* A modem, LV2 processor, soundboard, transport or device exposes audio
 * through the same PCM pin contract. This deliberately knows nothing
 * about the block's purpose or any separate byte/PTT/control pins. */
bool rr_audio_route_pcm_endpoint_port(const char *block_id, unsigned sample_rate_hz, bool output, rr_audio_route_port_descriptor_t *out);
bool rr_audio_route_transport_id(const char *rig_uuid, char *out, size_t capacity);
bool rr_audio_route_transport_port_at(const char *block_id, bool output, rr_audio_route_port_descriptor_t *out);
/* One mono graph pin per negotiated PCM lane. L is pin index 0;
 * R is index 1 only for a genuinely two-channel codec.
 * The input/output format is the negotiated codec's decoded PCM, not
 * the sample rate of the compressed media packet. */
unsigned rr_audio_route_transport_pin_count(unsigned channels);
bool rr_audio_route_transport_port_format_at(const char *block_id,
                                              bool output, unsigned rate_hz,
                                              unsigned channels, unsigned lane,
                                              rr_audio_route_port_descriptor_t *out);

bool rr_audio_route_codec_id(const char *rig_uuid, bool encode, char *out, size_t capacity);
bool rr_audio_route_codec_port_at(const char *block_id, bool encode, rr_audio_route_port_descriptor_t *out);
/* Generic capture/playback devices, independent of any rig backend.
 * The rig UUID identifies the configured instance until full graph-owned
 * device UUIDs replace this backwards-compatible inventory association. */
bool rr_audio_route_device_id(const char *rig_uuid, bool capture, char *out, size_t capacity);
bool rr_audio_route_device_port_at(const char *block_id, bool capture, unsigned rate_hz, rr_audio_route_port_descriptor_t *out);

const void *rr_audio_route_pcm_gain(const void *pcm, size_t bytes, unsigned gain_percent);
/* The same bounded topology feeds rrserver's remote catalog and any GTK/TUI
 * editor. IDs, nodes, ports and connectivity are not a UI implementation. */
typedef struct {
   const char *id, *label, *kind;
   bool source, sink;
   unsigned gain_percent;
} rr_audio_route_node_t;
typedef struct {
   unsigned src, dst;
} rr_audio_route_edge_t;
#define RR_AUDIO_ROUTE_MAX_NODES 5
#define RR_AUDIO_ROUTE_MAX_EDGES 4
typedef struct {
   unsigned node_count, edge_count;
   rr_audio_route_node_t nodes[RR_AUDIO_ROUTE_MAX_NODES];
   rr_audio_route_edge_t edges[RR_AUDIO_ROUTE_MAX_EDGES];
} rr_audio_route_topology_t;
/* Compiled executable RX paths for the currently supported graph. The
 * server runs these sinks, rather than independently reimplementing the
 * topology switches. TX/PTT are deliberately outside this execution plan. */
typedef struct {
   bool remote_rx, serial_rx;
   unsigned remote_gain_percent, serial_gain_percent;
} rr_audio_route_execution_t;
/* The canonical executable 16-kHz PCM fabric: two producers may tee
 * to any of three admitted sinks. All links are validated by the same
 * rr_audio_graph used by the local patchbay. Existing v2 topology accessors
 * remain for older clients but are not the server's routing executor. */
rr_audio_graph_t *rr_audio_route_fabric_create(const rr_audio_route_state_t *state);
rr_audio_graph_t *rr_audio_route_fabric_create_rate(const rr_audio_route_state_t *state, unsigned hq_rate);
/* Compose every rig explicitly provisioned in a server-wide document into
 * ONE shared PCM topology. UUID namespacing avoids cross-rig collisions.
 * NULL means a rate, topology or bounded graph capacity error; there is no
 * implicit cross-rig connection. Runtime registry rigs without an override
 * must be supplied by the host separately. */
rr_audio_graph_t *rr_audio_route_document_pcm_graph(const rr_audio_route_document_t *doc, unsigned hq_rate);
bool rr_audio_route_compile_execution(const rr_audio_route_state_t *state, rr_audio_route_execution_t *out);
bool rr_audio_route_topology(const rr_audio_route_state_t *state, rr_audio_route_topology_t *out);
/* Build the *same* core rr_audio_graph used locally. Server owns the
 * execution lifetime, client owns only a read-only projection. */
rr_audio_graph_t *rr_audio_route_graph_create(const rr_audio_route_state_t *state);
#endif
