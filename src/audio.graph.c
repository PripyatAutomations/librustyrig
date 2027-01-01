//      This is part of rustyrig-fw. https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/audio.graph.h>
#include <librustyrig/block.registry.h>
#include <librustyscript/signal.gate.h>
#include <string.h>
#include <stdlib.h>
/* Bounded process-local accounting. No allocations in the PCM callback.
 * The mutex protects the 64-bit totals on 32-bit targets too. Hash lookup
 * normally needs one or two probes; a full table refuses new IDs rather
 * than compromising audio. Permanent block deletion frees its slot. */
#define RR_PCM_ACCOUNT_SLOTS 4096u
typedef struct {
   char id[64];
   gboolean occupied, known[2];
   guint64 frames[2];
   gboolean queue_known, queue_range_known;
   guint32 queued_ms, queue_min_ms, queue_max_ms;
   guint64 dropped_frames, starvation_events;
   gint64 observed_us;
} rr_pcm_account_t;
static GMutex pcm_account_lock;
static rr_pcm_account_t pcm_accounts[RR_PCM_ACCOUNT_SLOTS];
static rr_pcm_account_t *pcm_account_find(const char *id, gboolean create) {
   if (!id || !*id || strlen(id) >= sizeof(pcm_accounts[0].id)) {
      return NULL;
   }
   const guint start = g_str_hash(id) % RR_PCM_ACCOUNT_SLOTS;
   rr_pcm_account_t *vacant = NULL;
   for (guint i = 0; i < RR_PCM_ACCOUNT_SLOTS; i++) {
      rr_pcm_account_t *entry = &pcm_accounts[(start + i) % RR_PCM_ACCOUNT_SLOTS];
      if (!entry->id[0] && !vacant) {
         vacant = entry;
      }
      if (!strcmp(entry->id, id)) {
         return entry;
      }
      if (!entry->occupied) {
         break;
      }
   }
   if (!create || !vacant) {
      return NULL;
   }
   vacant->occupied = TRUE;
   g_strlcpy(vacant->id, id, sizeof(vacant->id));
   return vacant;
}
void rr_audio_graph_pcm_account(const char *id, gboolean output, guint64 frames) {
   g_mutex_lock(&pcm_account_lock);
   rr_pcm_account_t *entry = pcm_account_find(id, TRUE);
   if (entry) {
      const unsigned side = output ? 1 : 0;
      entry->known[side] = TRUE;
      entry->frames[side] += MIN(frames, G_MAXUINT64 - entry->frames[side]);
      entry->observed_us = g_get_monotonic_time();
   }
   g_mutex_unlock(&pcm_account_lock);
}
static guint32 pcm_frames_ms(guint64 frames, guint32 rate) {
   if (!rate) return 0;
   return (guint32)MIN((long double)G_MAXUINT32, (long double)frames * 1000.L / rate);
}
void rr_audio_graph_pcm_queue_account(const char *id, guint32 rate, guint64 queued,
   gboolean range_known, guint64 minimum, guint64 maximum, guint64 dropped, guint64 starvation) {
   if (!rate) return;
   g_mutex_lock(&pcm_account_lock);
   rr_pcm_account_t *entry = pcm_account_find(id, TRUE);
   if (entry) {
      entry->queue_known = TRUE;
      entry->queue_range_known = range_known;
      entry->queued_ms = pcm_frames_ms(queued, rate);
      entry->queue_min_ms = pcm_frames_ms(minimum, rate);
      entry->queue_max_ms = pcm_frames_ms(maximum, rate);
      entry->dropped_frames = dropped;
      entry->starvation_events = starvation;
      entry->observed_us = g_get_monotonic_time();
   }
   g_mutex_unlock(&pcm_account_lock);
}
void rr_audio_graph_pcm_account_set(const char *id, guint64 input, guint64 output) {
   g_mutex_lock(&pcm_account_lock);
   rr_pcm_account_t *entry = pcm_account_find(id, TRUE);
   if (entry) {
      entry->known[0] = entry->known[1] = TRUE;
      entry->frames[0] = input;
      entry->frames[1] = output;
      entry->observed_us = g_get_monotonic_time();
   }
   g_mutex_unlock(&pcm_account_lock);
}
void rr_audio_graph_pcm_account_reset(const char *id) {
   g_mutex_lock(&pcm_account_lock);
   rr_pcm_account_t *entry = pcm_account_find(id, FALSE);
   if (entry) {
      memset(entry, 0, sizeof(*entry));
      entry->occupied = TRUE; /* Tombstone preserves the probe chain. */
   }
   g_mutex_unlock(&pcm_account_lock);
}
void rr_audio_graph_pcm_account_snapshot(rr_ag_view_node_t *node, const char *id) {
   if (!node) {
      return;
   }
   g_mutex_lock(&pcm_account_lock);
   const rr_pcm_account_t *entry = pcm_account_find(id, FALSE);
   node->pcm_input_frames_known = entry && entry->known[0];
   node->pcm_output_frames_known = entry && entry->known[1];
   node->pcm_input_frames = entry ? entry->frames[0] : 0;
   node->pcm_output_frames = entry ? entry->frames[1] : 0;
   if (entry && entry->queue_known) {
      node->pcm_telemetry_valid = TRUE;
      node->queued_ms = entry->queued_ms;
      node->queue_range_valid = entry->queue_range_known;
      node->queue_min_ms = entry->queue_min_ms;
      node->queue_max_ms = entry->queue_max_ms;
      node->dropped_frames = entry->dropped_frames;
      node->starvation_events = entry->starvation_events;
   }
   g_mutex_unlock(&pcm_account_lock);
}
static gint pcm_observation_recent(gconstpointer a, gconstpointer b) {
   const rr_ag_pcm_observation_t *x = a, *y = b;
   if (x->observed_us != y->observed_us) {
      return x->observed_us > y->observed_us ? -1 : 1;
   }
   return strcmp(x->id, y->id);
}
guint rr_audio_graph_pcm_account_list(rr_ag_pcm_observation_t *out, guint capacity) {
   if (!out || !capacity) {
      return 0;
   }
   /* Copy under the PCM lock; sort outside it. No callback allocates. */
   rr_ag_pcm_observation_t *all = g_new(rr_ag_pcm_observation_t, RR_PCM_ACCOUNT_SLOTS);
   guint count = 0;
   g_mutex_lock(&pcm_account_lock);
   for (guint i = 0; i < RR_PCM_ACCOUNT_SLOTS; i++) {
      const rr_pcm_account_t *entry = &pcm_accounts[i];
      if (!entry->id[0] || (!entry->known[0] && !entry->known[1] && !entry->queue_known)) {
         continue;
      }
      rr_ag_pcm_observation_t *row = &all[count++];
      *row = (rr_ag_pcm_observation_t){
         .input_known = entry->known[0], .output_known = entry->known[1],
         .input_frames = entry->frames[0], .output_frames = entry->frames[1],
         .queue_known = entry->queue_known, .queue_range_known = entry->queue_range_known,
         .queued_ms = entry->queued_ms, .queue_min_ms = entry->queue_min_ms,
         .queue_max_ms = entry->queue_max_ms, .dropped_frames = entry->dropped_frames,
         .starvation_events = entry->starvation_events, .observed_us = entry->observed_us};
      g_strlcpy(row->id, entry->id, sizeof(row->id));
   }
   g_mutex_unlock(&pcm_account_lock);
   qsort(all, count, sizeof(*all), pcm_observation_recent);
   count = MIN(count, capacity);
   memcpy(out, all, count * sizeof(*out));
   g_free(all);
   return count;
}
void rr_audio_graph_pcm_device_key(const char *device, char key[64]) {
   if (!key) {
      return;
   }
   key[0] = 0;
   if (!device || !*device) {
      return;
   }
   char *digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, device, -1);
   /* 224 bits of SHA-256 are sufficient to disambiguate physical URI IDs. */
   g_snprintf(key, 64, "dev:%.56s", digest);
   g_free(digest);
}
typedef struct {
   char id[64];
   rr_ag_node_type_t type;
   rr_ag_input_policy_t input_policy;
   rr_ag_health_t health;
   char route;
   guint32 pcm_input_rate_hz, pcm_output_rate_hz;
} rr_ag_node_t;
typedef struct {
   guint src, dst;
   rr_ag_link_type_t type;
   guint8 channels; /* source mask for existing graph consumers */
   guint8 src_channels, dst_channels, control_pin;
} rr_ag_edge_t;
struct rr_audio_graph {
   GArray *nodes, *edges;
   GArray *typed_ports, *typed_wires;
   guint64 next_typed_wire_id;
};
static gint lookup(const rr_audio_graph_t *g, const char *id) {
   if (!g || !id) {
      return -1;
   }

   for (guint i = 0; i < g->nodes->len; i++) {
      const rr_ag_node_t *n = &g_array_index(g->nodes, rr_ag_node_t, i);

      if (!strcmp(n->id, id)) {
         return (gint)i;
      }
   }

   return -1;
}

const char *rr_audio_graph_listen_bus(unsigned downstream_rate_hz, const char *requested_mixer) {
   if (!requested_mixer || !downstream_rate_hz || (downstream_rate_hz > 16000 && downstream_rate_hz != 44100 && downstream_rate_hz != 48000)) {
      return NULL;
   }
   const gboolean hq = downstream_rate_hz > 16000;
   if (hq) {
      return strcmp(requested_mixer, "local.mix.rx.hq") ? NULL : "local.mix.rx.hq";
   }
   if (!strcmp(requested_mixer, "local.mix.rx.lq") || !strcmp(requested_mixer, "local.mix.rx.hq")) {
      return "local.mix.rx.lq"; /* existing local.resample.rx.hq -> HQ output */
   }
   return NULL;
}

rr_audio_graph_t *rr_audio_graph_new(void) {
   rr_audio_graph_t *g = g_new0(rr_audio_graph_t, 1);
   g->nodes = g_array_new(FALSE, FALSE, sizeof(rr_ag_node_t));
   g->edges = g_array_new(FALSE, FALSE, sizeof(rr_ag_edge_t));
   g->typed_ports = g_array_new(FALSE, FALSE, sizeof(rr_ag_view_port_t));
   g->typed_wires = g_array_new(FALSE, FALSE, sizeof(rr_ag_view_typed_wire_t));
   g->next_typed_wire_id = 1;

   return g;
}

void rr_audio_graph_free(rr_audio_graph_t *g) {
   if (!g) {
      return;
   }
   g_array_unref(g->nodes);
   g_array_unref(g->edges);
   g_array_unref(g->typed_ports);
   g_array_unref(g->typed_wires);
   g_free(g);
}

bool rr_audio_graph_add_node(rr_audio_graph_t *g, const char *id, rr_ag_node_type_t type) {
   if (!g || !id || !*id || strlen(id) >= 64 || type > RR_AG_SINK || lookup(g, id) >= 0 || g->nodes->len >= RR_AUDIO_GRAPH_MAX_NODES) {
      return false;
   }
   rr_ag_node_t n = {.type = type, .health = RR_AG_STOPPED, .input_policy = type == RR_AG_MIXER ? RR_AG_INPUT_MIX : RR_AG_INPUT_SINGLE};
   g_strlcpy(n.id, id, sizeof(n.id));
   g_array_append_val(g->nodes, n);

   return true;
}

/* Validate the entire replacement set before changing any node. Old and new
 * IDs may swap places; endpoint indices remain stable through the commit. */
bool rr_audio_graph_rename_nodes(rr_audio_graph_t *g,
                                 const rr_ag_node_rename_t *renames, size_t count) {
   if (!g || (count && !renames)) return false;
   if (!count) return true;
   if (count > g->nodes->len) return false;
   guint indices[RR_AUDIO_GRAPH_MAX_NODES];
   char proposed[RR_AUDIO_GRAPH_MAX_NODES][64];
   for (guint i = 0; i < g->nodes->len; ++i)
      g_strlcpy(proposed[i], g_array_index(g->nodes, rr_ag_node_t, i).id, sizeof(proposed[i]));
   for (size_t i = 0; i < count; ++i) {
      if (!renames[i].from || !renames[i].to || !*renames[i].to ||
          strlen(renames[i].to) >= sizeof(proposed[0])) return false;
      gint idx = lookup(g, renames[i].from);
      if (idx < 0) return false;
      for (size_t j = 0; j < i; ++j)
         if (indices[j] == (guint)idx) return false;
      indices[i] = (guint)idx;
      g_strlcpy(proposed[idx], renames[i].to, sizeof(proposed[idx]));
   }
   for (guint i = 0; i < g->nodes->len; ++i)
      for (guint j = i + 1; j < g->nodes->len; ++j)
         if (!strcmp(proposed[i], proposed[j])) return false;
   for (guint i = 0; i < g->nodes->len; ++i)
      g_strlcpy(g_array_index(g->nodes, rr_ag_node_t, i).id,
                proposed[i], sizeof(proposed[i]));
   return true;
}
static bool graph_reaches(const rr_audio_graph_t *g, guint start, guint target);
static gint typed_port_lookup(const rr_audio_graph_t *g, guint32 node, guint32 socket) {
   for (guint i = 0; i < g->typed_ports->len; i++) {
      const rr_ag_view_port_t *port = &g_array_index(g->typed_ports, rr_ag_view_port_t, i);
      if (port->node == node && port->socket_id == socket)
         return (gint)i;
   }
   return -1;
}
bool rr_audio_graph_port_register_named(rr_audio_graph_t *g, const char *node,
                                        guint32 socket_id, guint32 signal_type,
                                        gboolean output, guint32 rate_hz,
                                        gboolean allow_mix, const char *label) {
   gint index = lookup(g, node);
   if (index < 0 || (label && (strlen(label) >= sizeof(((rr_ag_view_port_t *)0)->label) ||
                                  !g_utf8_validate(label, -1, NULL))) ||
       !socket_id || signal_type < RR_SIGNAL_BOOL ||
       (signal_type > RR_SIGNAL_REAL && signal_type != RR_AG_SIGNAL_MESSAGE) || g->typed_ports->len >= RR_AUDIO_GRAPH_MAX_TYPED_PORTS ||
       typed_port_lookup(g, (guint)index, socket_id) >= 0 ||
       (rate_hz && (rate_hz < 8000 || rate_hz > 192000)) ||
       (signal_type != RR_SIGNAL_PCM && rate_hz))
      return false;
   /* Explicit sockets declare their own direction; node presentation does not. */
   guint per_node = 0;
   for (guint i = 0; i < g->typed_ports->len; i++)
      if (g_array_index(g->typed_ports, rr_ag_view_port_t, i).node == (guint)index)
         per_node++;
   if (per_node >= RR_AUDIO_GRAPH_MAX_TYPED_PORTS_PER_NODE)
      return false;
   rr_ag_view_port_t port = {.node = (guint)index, .socket_id = socket_id,
      .signal_type = signal_type, .output = !!output,
      .rate_hz = rate_hz, .allow_mix = !!allow_mix};
   g_strlcpy(port.label, label ? label : "", sizeof(port.label));
   g_array_append_val(g->typed_ports, port);
   return true;
}
/* Keep the existing register path untouched; only explicitly declared
 * polymorphic ports take this opt-in route. Uses the same bounded graph
 * inventory and immutable stable socket identity. */
bool rr_audio_graph_port_register_accepted(rr_audio_graph_t *g,
   const char *node, guint32 socket_id, guint32 accepted_types,
   gboolean output, guint32 rate_hz, gboolean allow_mix, const char *label) {
   /* The existing audio graph transports the concrete 1..REAL types.
    * MIDI and MESSAGE require their separate provider transport contracts;
    * never claim execution support merely because a UI can display them. */
   const guint32 supported=(RR_SIGNAL_TYPE_BIT(RR_SIGNAL_REAL+1) - 2u);
   if (!accepted_types || (accepted_types & ~supported) ||
       (rate_hz && accepted_types != RR_SIGNAL_TYPE_BIT(RR_SIGNAL_PCM)))
      return false;
   if (!rr_audio_graph_port_register_named(g,node,socket_id,
           RR_SIGNAL_PCM,output,rate_hz,allow_mix,label))
      return false;
   gint node_index=lookup(g,node);
   gint port=typed_port_lookup(g,(guint)node_index,socket_id);
   if (port < 0) return false;
   rr_ag_view_port_t *p=&g_array_index(g->typed_ports,rr_ag_view_port_t,(guint)port);
   p->signal_type=RR_SIGNAL_ANY;
   p->accepted_types=accepted_types;
   return true;
}
bool rr_audio_graph_port_register_contract(rr_audio_graph_t *g,
   const char *node, guint32 socket_id,
   const rr_signal_port_contract_t *contract,
   guint32 rate_hz, gboolean allow_mix, const char *label) {
   if (!g || !contract || !rr_signal_contract_types(contract) ||
       !contract->port.id || !*contract->port.id ||
       contract->port.pin.role > RR_SIGNAL_ROLE_COS)
      return false;
   const guint32 type=(guint32)contract->port.pin.type;
   const guint32 mask=rr_signal_contract_types(contract);
   const gboolean output=contract->port.direction==RR_SIGNAL_OUTPUT;
   if (contract->port.direction!=RR_SIGNAL_OUTPUT &&
       contract->port.direction!=RR_SIGNAL_INPUT)
      return false;
   gboolean ok=type==RR_SIGNAL_ANY ?
      rr_audio_graph_port_register_accepted(g,node,socket_id,mask,
                                            output,rate_hz,allow_mix,label) :
      rr_audio_graph_port_register_named(g,node,socket_id,type,
                                         output,rate_hz,allow_mix,label);
   if (!ok) return false;
   const gint index=lookup(g,node);
   const gint slot=typed_port_lookup(g,(guint)index,socket_id);
   if (slot < 0) return false;
   g_array_index(g->typed_ports,rr_ag_view_port_t,(guint)slot).role=
      (guint32)contract->port.pin.role;
   return true;
}
/* One staged inventory transaction. We do not register half a module
 * when a later pin collides, is malformed, or exceeds node capacity.
 * Existing typed wires continue referring to the same socket IDs. */
bool rr_audio_graph_port_register_batch(rr_audio_graph_t *g,
    const char *node, const rr_block_pin_descriptor_t *pins, size_t count) {
   if (!g || !node || !*node || !pins || !count ||
       count > RR_AUDIO_GRAPH_MAX_TYPED_PORTS_PER_NODE ||
       lookup(g,node)<0) return false;
   rr_audio_graph_t draft=*g;
   draft.typed_ports=g_array_sized_new(FALSE,FALSE,sizeof(rr_ag_view_port_t),
                                     g->typed_ports->len+(guint)count);
   if (!draft.typed_ports) return false;
   if (g->typed_ports->len)
      g_array_append_vals(draft.typed_ports,g->typed_ports->data,
                          g->typed_ports->len);
   bool ok=true;
   for (size_t i=0;i<count;i++) {
      const rr_block_pin_descriptor_t *p=&pins[i];
      if (!rr_block_pin_descriptor_valid(p) ||
          !rr_audio_graph_port_register_contract(&draft,node,p->socket_id,
              &p->contract,p->rate_hz,p->allow_mix,p->label)) {
         ok=false;
         break;
      }
   }
   if (ok) {
      GArray *prior=g->typed_ports;
      g->typed_ports=draft.typed_ports;
      draft.typed_ports=prior;
   }
   g_array_unref(draft.typed_ports);
   return ok;
}
bool rr_audio_graph_port_register(rr_audio_graph_t *g, const char *node,
                                  guint32 socket_id, guint32 signal_type,
                                  gboolean output, guint32 rate_hz,
                                  gboolean allow_mix) {
   return rr_audio_graph_port_register_named(g, node, socket_id, signal_type,
                                             output, rate_hz, allow_mix, NULL);
}
bool rr_audio_graph_port_set_label(rr_audio_graph_t *g, const char *node,
                                   guint32 socket_id, const char *label) {
   gint index = lookup(g, node);
   if (index < 0 || !label || strlen(label) >= sizeof(((rr_ag_view_port_t *)0)->label) ||
       !g_utf8_validate(label, -1, NULL))
      return false;
   gint port = typed_port_lookup(g, (guint)index, socket_id);
   if (port < 0) return false;
   g_strlcpy(g_array_index(g->typed_ports, rr_ag_view_port_t, (guint)port).label,
             label, sizeof(((rr_ag_view_port_t *)0)->label));
   return true;
}
static gboolean typed_wire_id_used(const rr_audio_graph_t *g, guint64 id) {
   for (guint i = 0; i < g->typed_wires->len; i++)
      if (g_array_index(g->typed_wires, rr_ag_view_typed_wire_t, i).wire_id == id)
         return TRUE;
   return FALSE;
}
/* FNV-1a over fully qualified endpoint keys, not snapshot indices or labels. */
static guint64 typed_wire_namespace_id(const char *from, guint32 output,
                                       const char *to, guint32 input) {
   guint64 hash = G_GUINT64_CONSTANT(14695981039346656037);
   const char *parts[2] = {from, to};
   for (unsigned i = 0; i < 2; i++) {
      const unsigned char *bytes = (const unsigned char *)parts[i];
      do {
         hash ^= *bytes;
         hash *= G_GUINT64_CONSTANT(1099511628211);
      } while (*bytes++);
      guint32 socket = i ? input : output;
      for (unsigned k = 0; k < 4; k++) {
         hash ^= (socket >> (8 * k)) & 0xff;
         hash *= G_GUINT64_CONSTANT(1099511628211);
      }
   }
   return hash ? hash : 1;
}
bool rr_audio_graph_port_connect_typed(rr_audio_graph_t *g,
                                 const char *source, guint32 source_socket,
                                 const char *destination, guint32 destination_socket,
                                 guint32 requested_type, guint64 *wire_id) {
   gint a = lookup(g, source), b = lookup(g, destination);
   if (wire_id) *wire_id = 0;
   if (a < 0 || b < 0 || a == b || !g->next_typed_wire_id ||
       g->next_typed_wire_id == G_MAXUINT64 ||
       g->typed_wires->len >= RR_AUDIO_GRAPH_MAX_TYPED_WIRES)
      return false;
   gint x = typed_port_lookup(g, (guint)a, source_socket);
   gint y = typed_port_lookup(g, (guint)b, destination_socket);
   if (x < 0 || y < 0) return false;
   const rr_ag_view_port_t *src = &g_array_index(g->typed_ports, rr_ag_view_port_t, (guint)x);
   const rr_ag_view_port_t *dst = &g_array_index(g->typed_ports, rr_ag_view_port_t, (guint)y);
   guint32 resolved_type=0;
   if (src->signal_type==RR_AG_SIGNAL_MESSAGE ||
       dst->signal_type==RR_AG_SIGNAL_MESSAGE) {
      if (src->signal_type!=RR_AG_SIGNAL_MESSAGE ||
          dst->signal_type!=RR_AG_SIGNAL_MESSAGE ||
          (requested_type && requested_type!=RR_AG_SIGNAL_MESSAGE))
         return false;
      resolved_type=RR_AG_SIGNAL_MESSAGE;
   } else {
      rr_signal_port_contract_t from={
         .port={.id=source,.pin={(rr_signal_type_t)src->signal_type,
                                (rr_signal_role_t)src->role},
                .direction=RR_SIGNAL_OUTPUT},
         .accepted_types=src->accepted_types};
      rr_signal_port_contract_t to={
         .port={.id=destination,.pin={(rr_signal_type_t)dst->signal_type,
                                     (rr_signal_role_t)dst->role},
                .direction=RR_SIGNAL_INPUT},
         .accepted_types=dst->accepted_types};
      rr_signal_pin_t resolved={0};
      if (!rr_signal_contract_resolve(&from,&to,
             (rr_signal_type_t)requested_type,&resolved))
         return false;
      resolved_type=(guint32)resolved.type;
   }
   if (!src->output || dst->output ||
       (resolved_type == RR_SIGNAL_PCM &&
        src->rate_hz && dst->rate_hz && src->rate_hz != dst->rate_hz))
      return false;
   for (guint i = 0; i < g->typed_wires->len; i++) {
      const rr_ag_view_typed_wire_t *w =
         &g_array_index(g->typed_wires, rr_ag_view_typed_wire_t, i);
      if (w->dst == (guint)b && w->destination_socket == destination_socket &&
          (!dst->allow_mix || (w->src == (guint)a && w->source_socket == source_socket)))
         return false;
   }
   /* RPC request/reply legitimately travels in opposite directions
    * between the same two blocks. MESSAGE delivery is one-hop, never
    * recursively forwarded by this graph. Hosts must enforce message
    * TTL, deduplication and asynchronous scheduling at remote edges.
    * Preserve cycle prevention for audio, IQ and scalar signals. */
   if (resolved_type != RR_AG_SIGNAL_MESSAGE &&
       graph_reaches(g, (guint)b, (guint)a))
      return false;
   while (typed_wire_id_used(g, g->next_typed_wire_id) &&
          g->next_typed_wire_id < G_MAXUINT64 - 1)
      g->next_typed_wire_id++;
   if (typed_wire_id_used(g, g->next_typed_wire_id))
      return false;
   rr_ag_view_typed_wire_t edge = {
      .src = (guint)a, .dst = (guint)b,
      .source_socket = source_socket, .destination_socket = destination_socket,
      .signal_type = resolved_type, .wire_id = g->next_typed_wire_id++
   };
   g_array_append_val(g->typed_wires, edge);
   if (wire_id) *wire_id = edge.wire_id;
   return true;
}
bool rr_audio_graph_port_connect(rr_audio_graph_t *g,
                                 const char *source, guint32 source_socket,
                                 const char *destination, guint32 destination_socket,
                                 guint64 *wire_id) {
   return rr_audio_graph_port_connect_typed(g,source,source_socket,
                                           destination,destination_socket,
                                           RR_SIGNAL_ANY,wire_id);
}
bool rr_audio_graph_port_disconnect(rr_audio_graph_t *g, guint64 wire_id) {
   if (!g || !wire_id) return false;
   for (guint i = 0; i < g->typed_wires->len; i++) {
      if (g_array_index(g->typed_wires, rr_ag_view_typed_wire_t, i).wire_id != wire_id)
         continue;
      g_array_remove_index(g->typed_wires, i);
      return true;
   }
   return false;
}
/* A host chooses its scheduler and validates each sink; a connection by
 * itself cannot authorize PTT, GPIO, filesystem or network operations. */
/* Bound synchronous MESSAGE fan-out recursion. RPC request/reply wiring
 * intentionally permits opposite directions, but a callback must not
 * recursively flood the control thread on a malformed feedback graph.
 * Network adapters MUST still enforce remote correlation/TTL separately. */
static GPrivate rr_ag_message_depth=G_PRIVATE_INIT(NULL);
#define RR_AG_MESSAGE_MAX_DISPATCH_DEPTH 16u
gsize rr_audio_graph_port_emit(const rr_audio_graph_t *g,
                              const char *source, guint32 source_socket,
                              guint32 signal_type, const void *payload,
                              gsize bytes, rr_audio_graph_typed_receive_fn receive,
                              void *user) {
   if (!g || !receive || !payload || !bytes ||
       signal_type < RR_SIGNAL_BOOL || (signal_type > RR_SIGNAL_REAL && signal_type != RR_AG_SIGNAL_MESSAGE))
      return 0;
   if (signal_type == RR_AG_SIGNAL_MESSAGE &&
       bytes > RR_AG_MESSAGE_MAX_BYTES)
      return 0;
   gint node = lookup(g, source);
   if (node < 0) return 0;
   gint p = typed_port_lookup(g, (guint)node, source_socket);
   if (p < 0) return 0;
   const rr_ag_view_port_t *port =
      &g_array_index(g->typed_ports, rr_ag_view_port_t, (guint)p);
   if (!port->output ||
       (port->signal_type == RR_SIGNAL_ANY ?
        !(port->accepted_types & RR_SIGNAL_TYPE_BIT(signal_type)) :
        port->signal_type != signal_type))
      return 0;
   guint depth=0;
   if(signal_type==RR_AG_SIGNAL_MESSAGE) {
      depth=GPOINTER_TO_UINT(g_private_get(&rr_ag_message_depth));
      if(depth>=RR_AG_MESSAGE_MAX_DISPATCH_DEPTH)return 0;
      g_private_set(&rr_ag_message_depth,GUINT_TO_POINTER(depth+1u));
   }
   gsize delivered = 0;
   for (guint i = 0; i < g->typed_wires->len; i++) {
      const rr_ag_view_typed_wire_t *wire =
         &g_array_index(g->typed_wires, rr_ag_view_typed_wire_t, i);
      if (wire->src != (guint)node || wire->source_socket != source_socket ||
          wire->signal_type != signal_type || wire->dst >= g->nodes->len)
         continue;
      const rr_ag_node_t *dst =
         &g_array_index(g->nodes, rr_ag_node_t, wire->dst);
      if (!receive(dst->id, wire->destination_socket, signal_type,
                   payload, bytes, user))
         break;
      delivered++;
   }
   if(signal_type==RR_AG_SIGNAL_MESSAGE)
      g_private_set(&rr_ag_message_depth,GUINT_TO_POINTER(depth));
   return delivered;
}

bool rr_audio_graph_set_input_policy(rr_audio_graph_t *g, const char *id, rr_ag_input_policy_t policy) {
   gint index = lookup(g, id);
   if (index < 0 || policy < RR_AG_INPUT_SINGLE || policy > RR_AG_INPUT_MIX) {
      return false;
   }
   /* Producers declare policy before publishing any incoming edges. */
   for (guint i = 0; i < g->edges->len; i++) {
      if (g_array_index(g->edges, rr_ag_edge_t, i).dst == (guint)index) {
         return false;
      }
   }
   g_array_index(g->nodes, rr_ag_node_t, (guint)index).input_policy = policy;
   return true;
}

/* A bypass edge is a conditional alternative, not a feedback connection. Refuse cycles in the union of normal and fallback edges. */
static bool graph_reaches(const rr_audio_graph_t *g, guint start, guint target) {
   bool visited[RR_AUDIO_GRAPH_MAX_NODES] = {0};
   guint queue[RR_AUDIO_GRAPH_MAX_NODES], head = 0, tail = 0;
   queue[tail++] = start;
   visited[start] = true;
   while (head < tail) {
      guint current = queue[head++];

      if (current == target) {
         return true;
      }

      for (guint i = 0; i < g->edges->len; i++) {
         const rr_ag_edge_t *e = &g_array_index(g->edges, rr_ag_edge_t, i);
         if (e->src == current && !visited[e->dst]) {
            visited[e->dst] = true;
            queue[tail++] = e->dst;
         }
      }
      for (guint i = 0; i < g->typed_wires->len; i++) {
         const rr_ag_view_typed_wire_t *w =
            &g_array_index(g->typed_wires, rr_ag_view_typed_wire_t, i);
         if (w->src == current && !visited[w->dst]) {
            visited[w->dst] = true;
            queue[tail++] = w->dst;
         }
      }
   }
   return false;
}

/* Only PCM edges participate in rate-domain validation: numeric,
 * boolean and PTT control edges never cause audio resampling. */
static bool graph_pcm_edge(const rr_ag_edge_t *edge) {
   return edge->type == RR_AG_NORMAL || edge->type == RR_AG_BYPASS;
}
static bool graph_pcm_rate_valid(const rr_audio_graph_t *g) {
   /* Exact clock-domain boundaries are mandatory. The old blanket
    * "one SRC per path" rule incorrectly rejected valid topologies with
    * intervening fixed-rate DSP stages. The negotiated plan minimizes
    * unnecessary conversions; the graph validator enforces type/rate
    * correctness regardless of how many genuine boundaries a path has. */
   for (guint n = 0; n < g->nodes->len; n++) {
      const rr_ag_node_t *node = &g_array_index(g->nodes, rr_ag_node_t, n);
      if (node->pcm_input_rate_hz && node->pcm_output_rate_hz &&
          node->pcm_input_rate_hz != node->pcm_output_rate_hz &&
          node->type != RR_AG_PROCESSOR)
         return false;
   }
   for (guint i = 0; i < g->edges->len; i++) {
      const rr_ag_edge_t *edge = &g_array_index(g->edges, rr_ag_edge_t, i);
      if (!graph_pcm_edge(edge)) continue;
      const rr_ag_node_t *source = &g_array_index(g->nodes, rr_ag_node_t, edge->src);
      const rr_ag_node_t *dest = &g_array_index(g->nodes, rr_ag_node_t, edge->dst);
      if (source->pcm_output_rate_hz && dest->pcm_input_rate_hz &&
          source->pcm_output_rate_hz != dest->pcm_input_rate_hz)
         return false;
   }
   return true;
}
bool rr_audio_graph_set_pcm_rates(rr_audio_graph_t *g, const char *id, guint32 input_rate_hz, guint32 output_rate_hz) {
   gint index = lookup(g, id);
   if (index < 0 || input_rate_hz > 192000u || output_rate_hz > 192000u || (input_rate_hz && input_rate_hz < 8000u) ||
       (output_rate_hz && output_rate_hz < 8000u)) {
      return false;
   }
   rr_ag_node_t *node = &g_array_index(g->nodes, rr_ag_node_t, (guint)index);
   if ((node->type == RR_AG_SOURCE && input_rate_hz) || (node->type == RR_AG_SINK && output_rate_hz)) {
      return false;
   }
   guint32 old_input = node->pcm_input_rate_hz;
   guint32 old_output = node->pcm_output_rate_hz;
   node->pcm_input_rate_hz = input_rate_hz;
   node->pcm_output_rate_hz = output_rate_hz;
   if (!graph_pcm_rate_valid(g)) {
      node->pcm_input_rate_hz = old_input;
      node->pcm_output_rate_hz = old_output;
      return false;
   }
   return true;
}
bool rr_audio_graph_add_port_link(rr_audio_graph_t *g, const char *src, const char *dst, rr_ag_link_type_t type, unsigned src_channels, unsigned dst_channels) {
   gint a = lookup(g, src), b = lookup(g, dst);

   if (a < 0 || b < 0 || a == b || type > RR_AG_CONTROL || !src_channels || !dst_channels || (src_channels & ~RR_AG_CHANNEL_STEREO) ||
       (dst_channels & ~RR_AG_CHANNEL_STEREO) || g->edges->len >= RR_AUDIO_GRAPH_MAX_LINKS) {
      return false;
   }
   const rr_ag_node_t *from = &g_array_index(g->nodes, rr_ag_node_t, (guint)a);
   const rr_ag_node_t *to = &g_array_index(g->nodes, rr_ag_node_t, (guint)b);

   if (from->type == RR_AG_SINK || to->type == RR_AG_SOURCE || graph_reaches(g, (guint)b, (guint)a)) {
      return false;
   }

   /* Every PCM cable is independently addressable.  Even when L and R
    * connect the same pair of nodes, never combine them into one edge:
    * disconnecting either pin must leave the other untouched. */
   for (guint i = 0; i < g->edges->len; i++) {
      const rr_ag_edge_t *e = &g_array_index(g->edges, rr_ag_edge_t, i);
      if (e->dst != (guint)b || e->type != type) continue;
      if (e->src == (guint)a && e->src_channels == src_channels &&
          e->dst_channels == dst_channels) return false;

      const gboolean per_channel = to->input_policy == RR_AG_INPUT_PER_CHANNEL;
      const rr_ag_node_t *prior = &g_array_index(g->nodes, rr_ag_node_t, e->src);
      /* rig.sink is a presentation view of the same TX bus.  The
       * transport and modem patch remain distinct inputs to that view. */
      const gboolean modem = type == RR_AG_NORMAL &&
         !strcmp(to->id, "rig.sink") &&
         g_str_has_prefix(from->id, "modem") &&
         g_str_has_suffix(from->id, ".tx");
      const gboolean transport = type == RR_AG_NORMAL &&
         !strcmp(to->id, "rig.sink") && !strcmp(from->id, "tx.transport");
      const gboolean prior_modem = g_str_has_prefix(prior->id, "modem") &&
         g_str_has_suffix(prior->id, ".tx");
      const gboolean prior_transport = !strcmp(prior->id, "tx.transport");
      const gboolean shared_tx_view =
         (modem && (prior_transport || prior_modem)) ||
         (transport && prior_modem);

      if (to->input_policy != RR_AG_INPUT_MIX && !shared_tx_view) {
         if (per_channel) {
            if (e->dst_channels & dst_channels) return false;
         } else {
            return false;
         }
      }
   }

   rr_ag_edge_t e = {.src = (guint)a,
                     .dst = (guint)b,
                     .type = type,
                     .channels = (guint8)src_channels,
                     .src_channels = (guint8)src_channels,
                     .dst_channels = (guint8)dst_channels};
   g_array_append_val(g->edges, e);
   if (!graph_pcm_rate_valid(g)) {
      g_array_remove_index(g->edges, g->edges->len - 1);
      return false;
   }
   return true;
}

bool rr_audio_graph_add_numeric_link(rr_audio_graph_t *g, const char *source, const char *oscillator, unsigned input) {
   gint a = lookup(g, source), b = lookup(g, oscillator);
   if (a < 0 || b < 0 || a == b || input > 2 || g->edges->len >= 512 ||
       !(g_str_has_prefix(source, "control.") ||
         (g_str_has_prefix(source, "proc.utility.") && (g_str_has_prefix(oscillator, "proc.utility.") || g_str_has_prefix(oscillator, "meter.voltage.")))) ||
       !(g_str_has_prefix(oscillator, "osc.") || (g_str_has_prefix(oscillator, "soundboard.") && input == 0) ||
         g_str_has_prefix(oscillator, "proc.utility.") || (g_str_has_prefix(oscillator, "meter.voltage.") && input == 0)) ||
       (g_array_index(g->nodes, rr_ag_node_t, (guint)a).type != RR_AG_SOURCE &&
        !(g_str_has_prefix(source, "proc.utility.") && g_array_index(g->nodes, rr_ag_node_t, (guint)a).type == RR_AG_PROCESSOR)) ||
       (g_array_index(g->nodes, rr_ag_node_t, (guint)b).type != RR_AG_SOURCE &&
        !(g_str_has_prefix(oscillator, "proc.utility.") && g_array_index(g->nodes, rr_ag_node_t, (guint)b).type == RR_AG_PROCESSOR) &&
        !(g_str_has_prefix(oscillator, "meter.voltage.") && g_array_index(g->nodes, rr_ag_node_t, (guint)b).type == RR_AG_SINK))) {
      return false;
   }
   for (guint i = 0; i < g->edges->len; i++) {
      const rr_ag_edge_t *edge = &g_array_index(g->edges, rr_ag_edge_t, i);
      if (edge->dst == (guint)b && edge->type == RR_AG_NUMBER && edge->control_pin == input) {
         return false;
      }
   }
   rr_ag_edge_t edge = {.src = (guint)a,
                        .dst = (guint)b,
                        .type = RR_AG_NUMBER,
                        .control_pin = (guint8)input,
                        .channels = RR_AG_CHANNEL_LEFT,
                        .src_channels = RR_AG_CHANNEL_LEFT,
                        .dst_channels = RR_AG_CHANNEL_LEFT};
   g_array_append_val(g->edges, edge);
   return true;
}

bool rr_audio_graph_add_channel_link(rr_audio_graph_t *g, const char *src, const char *dst, rr_ag_link_type_t type, unsigned channels) {
   /* Legacy callers may still ask to link an L/R pair in one operation.
    * Split it into two editable wires wherever the receiver supports
    * channel-specific inputs. Keep SINGLE inputs atomic for old schemas. */
   if (g && channels == RR_AG_CHANNEL_STEREO && type == RR_AG_NORMAL) {
      const gint index = lookup(g, dst);
      if (index >= 0) {
         const rr_ag_node_t *receiver =
            &g_array_index(g->nodes, rr_ag_node_t, (guint)index);
         if (receiver->input_policy != RR_AG_INPUT_SINGLE) {
            const guint initial = g->edges->len;
            if (initial + 2 > RR_AUDIO_GRAPH_MAX_LINKS)
               return false;
            if (rr_audio_graph_add_port_link(g, src, dst, type,
                                             RR_AG_CHANNEL_LEFT, RR_AG_CHANNEL_LEFT) &&
                rr_audio_graph_add_port_link(g, src, dst, type,
                                             RR_AG_CHANNEL_RIGHT, RR_AG_CHANNEL_RIGHT))
               return true;
            /* Failure must never leave a half-connected stereo request. */
            g_array_set_size(g->edges, initial);
            return false;
         }
      }
   }
   return rr_audio_graph_add_port_link(g, src, dst, type, channels, channels);
}

bool rr_audio_graph_add_link(rr_audio_graph_t *g, const char *src, const char *dst, rr_ag_link_type_t type) {
   return rr_audio_graph_add_channel_link(g, src, dst, type, RR_AG_CHANNEL_STEREO);
}

bool rr_audio_graph_set_health(rr_audio_graph_t *g, const char *id, rr_ag_health_t health) {
   gint index = lookup(g, id);

   if (index < 0 || health > RR_AG_FAILED) {
      return false;
   }
   g_array_index(g->nodes, rr_ag_node_t, (guint)index).health = health;

   return true;
}

const char *rr_audio_graph_input(const rr_audio_graph_t *g, const char *dst) {
   gint index = lookup(g, dst);

   if (index < 0) {
      return NULL;
   }

   if (g_array_index(g->nodes, rr_ag_node_t, (guint)index).input_policy == RR_AG_INPUT_MIX) {
      return NULL; /* A mixer consumes multiple inputs; no single arbitration. */
   }
   const rr_ag_node_t *normal = NULL, *fallback = NULL;

   for (guint i = 0; i < g->edges->len; i++) {
      const rr_ag_edge_t *e = &g_array_index(g->edges, rr_ag_edge_t, i);

      if (e->dst != (guint)index) {
         continue;
      }
      const rr_ag_node_t *source = &g_array_index(g->nodes, rr_ag_node_t, e->src);

      if (e->type == RR_AG_NORMAL) {
         normal = source;
      } else {
         fallback = source;
      }
   }

   if (normal && normal->health != RR_AG_FAILED) {
      return normal->id;
   }

   if (normal && normal->health == RR_AG_FAILED && fallback && fallback->health == RR_AG_HEALTHY) {
      return fallback->id;
   }

   return NULL;
}

guint rr_audio_graph_node_count(const rr_audio_graph_t *g) {
   return g ? g->nodes->len : 0;
}

guint rr_audio_graph_link_count(const rr_audio_graph_t *g) {
   return g ? g->edges->len : 0;
}

/* Legacy L/R links and typed PCM links are separate graph projections.
 * An inactive saved cable is a configuration template, not ancestry. */
static bool origin_legacy_edge(const rr_audio_graph_snapshot_t *snap,
                              const rr_ag_view_link_t *link,
                              unsigned first,unsigned channels) {
   if(link->inactive || link->src>=snap->node_count || link->dst>=snap->node_count ||
      (link->kind!=RR_AG_NORMAL && link->kind!=RR_AG_BYPASS))return false;
   return link->dst!=first ||
      ((link->dst_channels?link->dst_channels:link->channels)&channels);
}
/* One PCM-only origin collector shared by scripts, GTK archives and
 * clients of the public graph model. A root is a terminal producer in the
 * available snapshot, NOT necessarily the physical source of its samples. */
bool rr_audio_graph_snapshot_origins(const rr_audio_graph_snapshot_t *snap, const char *start, unsigned destination_channels, rr_ag_origins_t *out) {
   if (!snap || !start || !*start || !out || !destination_channels || (destination_channels & ~RR_AG_CHANNEL_STEREO) ||
       snap->node_count > RR_AUDIO_GRAPH_MAX_NODES || snap->link_count > RR_AUDIO_GRAPH_MAX_LINKS ||
       snap->typed_wire_count > RR_AUDIO_GRAPH_MAX_TYPED_WIRES) {
      return false;
   }
   memset(out, 0, sizeof(*out));
   unsigned first = snap->node_count;
   for (unsigned i = 0; i < snap->node_count; i++) {
      if (!memchr(snap->nodes[i].id,0,sizeof(snap->nodes[i].id)))return false;
      if (!strcmp(snap->nodes[i].id, start)) {
         first = i;
         break;
      }
   }
   if (first == snap->node_count) {
      return false;
   }
   bool seen[RR_AUDIO_GRAPH_MAX_NODES] = {0};
   unsigned incoming_count[RR_AUDIO_GRAPH_MAX_NODES]={0};
   unsigned queue[RR_AUDIO_GRAPH_MAX_NODES], head = 0, tail = 0;
   queue[tail++] = first;
   seen[first] = true;
   while (head < tail) {
      unsigned at = queue[head++];
      for (unsigned e = 0; e < snap->link_count; e++) {
         const rr_ag_view_link_t *link = &snap->links[e];
         if(link->dst!=at || !origin_legacy_edge(snap,link,first,destination_channels))
            continue;
         incoming_count[at]++;
         if (!seen[link->src]) {
            seen[link->src] = true;
            queue[tail++] = link->src; /* at most node_count unique indices */
         }
      }
      /* Typed PCM links also belong to the real ancestry. Other payload
       * types are not audio, regardless of their nodes' class or labels. */
      for (unsigned e = 0; e < snap->typed_wire_count &&
                           e < RR_AUDIO_GRAPH_MAX_TYPED_WIRES; e++) {
         const rr_ag_view_typed_wire_t *wire = &snap->typed_wires[e];
         if (wire->signal_type != RR_SIGNAL_PCM || wire->dst != at ||
             wire->src >= snap->node_count)
            continue;
         incoming_count[at]++;
         if(seen[wire->src])continue;
         seen[wire->src] = true;
         queue[tail++] = wire->src;
      }
   }
   out->visited_nodes = tail;
   for (unsigned i = 0; i < snap->node_count; i++) {
      if (!seen[i]) {
         continue;
      }
      if(incoming_count[i])continue;
      if (snap->nodes[i].type != RR_AG_SOURCE) {
         out->unresolved_boundary = TRUE;
         continue;
      }
      /* Some sources are numeric-only control blocks. A control socket
       * is never an audio origin, even though both share a graph node. */
      bool has_pcm_output = false, has_control_output = false;
      for (unsigned e = 0; e < snap->link_count; e++) {
         const rr_ag_view_link_t *link = &snap->links[e];
         if (link->src != i || link->inactive || link->dst>=snap->node_count) {
            continue;
         }
         if (link->kind == RR_AG_NORMAL || link->kind == RR_AG_BYPASS) {
            has_pcm_output = true;
         } else {
            has_control_output = true;
         }
      }
      for (unsigned e = 0; e < snap->typed_wire_count &&
                           e < RR_AUDIO_GRAPH_MAX_TYPED_WIRES; e++) {
         const rr_ag_view_typed_wire_t *wire = &snap->typed_wires[e];
         if (wire->src != i || wire->dst>=snap->node_count) continue;
         if (wire->signal_type == RR_SIGNAL_PCM)
            has_pcm_output = true;
         else
            has_control_output = true;
      }
      if (has_control_output && !has_pcm_output) {
         out->unresolved_boundary = TRUE;
         continue;
      }
      out->nodes[out->candidate_count++] = i;
   }
   /* A cycle reachable upstream can coexist with a physical source.
    * Do not silently report that source as the sole origin. Kahn's
    * bounded traversal removes roots and counts every reachable node;
    * duplicate edges are counted and removed consistently. */
   head=tail=0;
   for(unsigned i=0;i<snap->node_count;i++)
      if(seen[i] && !incoming_count[i])queue[tail++]=i;
   while(head<tail) {
      unsigned at=queue[head++];
      for(unsigned e=0;e<snap->link_count;e++) {
         const rr_ag_view_link_t *link=&snap->links[e];
         if(link->src!=at || !origin_legacy_edge(snap,link,first,destination_channels) ||
            !seen[link->dst])continue;
         if(--incoming_count[link->dst]==0)queue[tail++]=link->dst;
      }
      for(unsigned e=0;e<snap->typed_wire_count;e++) {
         const rr_ag_view_typed_wire_t *wire=&snap->typed_wires[e];
         if(wire->src!=at || wire->signal_type!=RR_SIGNAL_PCM ||
            wire->dst>=snap->node_count || !seen[wire->dst])continue;
         if(--incoming_count[wire->dst]==0)queue[tail++]=wire->dst;
      }
   }
   if(tail!=out->visited_nodes)out->unresolved_boundary=TRUE;
   out->status = out->unresolved_boundary    ? RR_AG_ORIGIN_UNKNOWN
                 : out->candidate_count > 1  ? RR_AG_ORIGIN_AMBIGUOUS
                 : out->candidate_count == 1 ? RR_AG_ORIGIN_SINGLE_CANDIDATE
                                             : RR_AG_ORIGIN_UNKNOWN;
   return true;
}

bool rr_audio_graph_snapshot(const rr_audio_graph_t *g, rr_audio_graph_snapshot_t *out) {
   if (!g || !out || g->nodes->len > RR_AUDIO_GRAPH_MAX_NODES || g->edges->len > RR_AUDIO_GRAPH_MAX_LINKS) {
      return false;
   }
   memset(out, 0, sizeof(*out));
   out->node_count = g->nodes->len;
   out->link_count = g->edges->len;
   out->typed_port_count = g->typed_ports->len;
   out->typed_wire_count = g->typed_wires->len;
   if (out->typed_port_count > RR_AUDIO_GRAPH_MAX_TYPED_PORTS ||
       out->typed_wire_count > RR_AUDIO_GRAPH_MAX_TYPED_WIRES)
      return false;
   if (g->typed_ports->len)
      memcpy(out->typed_ports, g->typed_ports->data,
             g->typed_ports->len * sizeof(rr_ag_view_port_t));
   if (g->typed_wires->len)
      memcpy(out->typed_wires, g->typed_wires->data,
             g->typed_wires->len * sizeof(rr_ag_view_typed_wire_t));

   for (guint i = 0; i < g->nodes->len; i++) {
      const rr_ag_node_t *n = &g_array_index(g->nodes, rr_ag_node_t, i);
      rr_ag_view_node_t *view = &out->nodes[i];
      g_strlcpy(view->id, n->id, sizeof(view->id));
      view->type = n->type;
      view->input_policy = n->input_policy;
      view->health = n->health;
      view->route = n->route;
      /* Keep the old view fields while exposing declared clock domains for
       * editors. Converters publish their input and downstream rate. */
      view->rate_hz = n->pcm_input_rate_hz ? n->pcm_input_rate_hz : n->pcm_output_rate_hz;
      view->resampling = n->pcm_input_rate_hz && n->pcm_output_rate_hz && n->pcm_input_rate_hz != n->pcm_output_rate_hz;
      view->downstream_rate_hz = view->resampling ? n->pcm_output_rate_hz : 0;
      view->rate_requested = view->rate_hz != 0;
   }

   for (guint i = 0; i < g->edges->len; i++) {
      const rr_ag_edge_t *e = &g_array_index(g->edges, rr_ag_edge_t, i);
      out->links[i] = (rr_ag_view_link_t){.src = e->src,
                                          .dst = e->dst,
                                          .kind = e->type,
                                          .channels = e->src_channels,
                                          .src_channels = e->src_channels,
                                          .dst_channels = e->dst_channels,
                                          .control_pin = e->control_pin};
   }

   return true;
}

/* Merge a self-contained PCM subgraph without making a separate runtime
 * graph for each rig. Validate the entire candidate and publish atomically.
 * This is the same headless topology type used by local Routing. */
bool rr_audio_graph_append_pcm_snapshot(rr_audio_graph_t *graph, const rr_audio_graph_snapshot_t *source, const char *namespace_id) {
   if (!graph || !source || !namespace_id || !*namespace_id ||
       source->node_count > RR_AUDIO_GRAPH_MAX_NODES || source->link_count > RR_AUDIO_GRAPH_MAX_LINKS ||
       source->typed_port_count > RR_AUDIO_GRAPH_MAX_TYPED_PORTS ||
       source->typed_wire_count > RR_AUDIO_GRAPH_MAX_TYPED_WIRES ||
       graph->nodes->len + source->node_count > RR_AUDIO_GRAPH_MAX_NODES ||
       graph->edges->len + source->link_count > RR_AUDIO_GRAPH_MAX_LINKS ||
       graph->typed_ports->len + source->typed_port_count > RR_AUDIO_GRAPH_MAX_TYPED_PORTS ||
       graph->typed_wires->len + source->typed_wire_count > RR_AUDIO_GRAPH_MAX_TYPED_WIRES) {
      return false;
   }
   rr_audio_graph_t *draft = rr_audio_graph_new();
   if (!draft)
      return false;
   if (graph->nodes->len)
      g_array_append_vals(draft->nodes, graph->nodes->data, graph->nodes->len);
   if (graph->edges->len)
      g_array_append_vals(draft->edges, graph->edges->data, graph->edges->len);
   if (graph->typed_ports->len)
      g_array_append_vals(draft->typed_ports, graph->typed_ports->data, graph->typed_ports->len);
   if (graph->typed_wires->len)
      g_array_append_vals(draft->typed_wires, graph->typed_wires->data, graph->typed_wires->len);
   draft->next_typed_wire_id = graph->next_typed_wire_id;
   char ids[RR_AUDIO_GRAPH_MAX_NODES][64];
   bool ok = true;
   for (unsigned i = 0; ok && i < source->node_count; i++) {
      const rr_ag_view_node_t *n = &source->nodes[i];
      int size = g_snprintf(ids[i], sizeof(ids[i]), "%s.%s", namespace_id, n->id);
      if (size <= 0 || size >= (int)sizeof(ids[i]) || n->type > RR_AG_SINK ||
          n->input_policy > RR_AG_INPUT_MIX || n->health > RR_AG_FAILED) {
         ok = false;
         break;
      }
      guint32 input_rate = n->type == RR_AG_SOURCE ? 0 : n->rate_hz;
      guint32 output_rate = n->type == RR_AG_SINK ? 0 : (n->downstream_rate_hz ? n->downstream_rate_hz : n->rate_hz);
      ok = rr_audio_graph_add_node(draft, ids[i], n->type) &&
           rr_audio_graph_set_input_policy(draft, ids[i], n->input_policy) &&
           rr_audio_graph_set_pcm_rates(draft, ids[i], input_rate, output_rate) &&
           rr_audio_graph_set_health(draft, ids[i], n->health);
      if (ok && n->route)
         ok = rr_audio_graph_set_route(draft, ids[i], n->route);
   }
   for (unsigned i = 0; ok && i < source->link_count; i++) {
      const rr_ag_view_link_t *e = &source->links[i];
      if (e->src >= source->node_count || e->dst >= source->node_count || e->kind > RR_AG_CONTROL) {
         ok = false;
         break;
      }
      /* Numeric controls have a separate typed property protocol.
       * Reject rather than silently converting them to PCM cables. */
      if (e->kind == RR_AG_NUMBER) {
         ok = false;
         break;
      }
      ok = rr_audio_graph_add_port_link(draft, ids[e->src], ids[e->dst], e->kind,
                                        e->src_channels ? e->src_channels : e->channels,
                                        e->dst_channels ? e->dst_channels : e->channels);
   }
   for (unsigned i = 0; ok && i < source->typed_port_count; i++) {
      const rr_ag_view_port_t *p = &source->typed_ports[i];
      if (p->node >= source->node_count) {
         ok = false;
      } else if (p->signal_type == RR_AG_SIGNAL_MESSAGE) {
         ok = !p->accepted_types && !p->role &&
            rr_audio_graph_port_register_named(draft,ids[p->node],
              p->socket_id,p->signal_type,p->output,p->rate_hz,
              p->allow_mix,p->label);
      } else {
         rr_signal_port_contract_t contract={
            .port={.id=p->label[0]?p->label:"socket",
               .pin={(rr_signal_type_t)p->signal_type,
                     (rr_signal_role_t)p->role},
               .direction=p->output?RR_SIGNAL_OUTPUT:RR_SIGNAL_INPUT},
            .accepted_types=p->accepted_types
         };
         ok = rr_audio_graph_port_register_contract(draft,ids[p->node],
              p->socket_id,&contract,p->rate_hz,p->allow_mix,p->label);
      }
   }
   for (unsigned i = 0; ok && i < source->typed_wire_count; i++) {
      const rr_ag_view_typed_wire_t *w = &source->typed_wires[i];
      ok = w->src < source->node_count && w->dst < source->node_count &&
         rr_audio_graph_port_connect_typed(draft, ids[w->src], w->source_socket,
                                           ids[w->dst], w->destination_socket,
                                           w->signal_type, NULL);
      if (ok) {
         rr_ag_view_typed_wire_t *attached =
            &g_array_index(draft->typed_wires, rr_ag_view_typed_wire_t,
                           draft->typed_wires->len - 1);
         guint64 stable_id = typed_wire_namespace_id(ids[w->src], w->source_socket,
                                                     ids[w->dst], w->destination_socket);
         ok = attached->signal_type == w->signal_type;
         for (guint j = 0; ok && j + 1 < draft->typed_wires->len; j++)
            if (g_array_index(draft->typed_wires, rr_ag_view_typed_wire_t, j).wire_id == stable_id)
               ok = false;
         if (ok)
            attached->wire_id = stable_id;
      }
   }
   if (ok) {
      GArray *old_nodes = graph->nodes, *old_edges = graph->edges;
      GArray *old_ports = graph->typed_ports, *old_wires = graph->typed_wires;
      graph->nodes = draft->nodes;
      graph->edges = draft->edges;
      graph->typed_ports = draft->typed_ports;
      graph->typed_wires = draft->typed_wires;
      graph->next_typed_wire_id = draft->next_typed_wire_id;
      draft->nodes = old_nodes;
      draft->edges = old_edges;
      draft->typed_ports = old_ports;
      draft->typed_wires = old_wires;
   }
   rr_audio_graph_free(draft);
   return ok;
}

bool rr_audio_graph_set_route(rr_audio_graph_t *g, const char *id, char route) {
   gint index = lookup(g, id);

   if (index < 0 || !strchr("LRSM", route)) {
      return false;
   }
   g_array_index(g->nodes, rr_ag_node_t, (guint)index).route = route;

   return true;
}

/* One canonical traversal for the client core, GTK provenance consumers and
 * RustyScript. Link types are explicit; no path implies transmit authority.
 * Results are value copies of indices in the supplied immutable snapshot. */
/* Search the saved route, not only its presently executable legs. The
 * snapshot walker deliberately ignores inactive edges, so it cannot serve
 * source format migration. Breadth-first order selects the closest input;
 * node and socket order make ties deterministic. */
bool rr_audio_graph_snapshot_find_downstream_pcm(
   const rr_audio_graph_snapshot_t *snapshot, const char *source,
   guint32 rate_hz, rr_ag_pcm_candidate_t *result) {
   if (!snapshot || !source || !*source || !result ||
       (rate_hz != 16000 && rate_hz != 44100 && rate_hz != 48000) ||
       snapshot->node_count > RR_AUDIO_GRAPH_MAX_NODES ||
       snapshot->link_count > RR_AUDIO_GRAPH_MAX_LINKS ||
       snapshot->typed_port_count > RR_AUDIO_GRAPH_MAX_TYPED_PORTS ||
       snapshot->typed_wire_count > RR_AUDIO_GRAPH_MAX_TYPED_WIRES)
      return false;
   unsigned first = snapshot->node_count;
   for (unsigned i = 0; i < snapshot->node_count; i++)
      if (!strcmp(snapshot->nodes[i].id, source)) {
         first = i;
         break;
      }
   if (first == snapshot->node_count) return false;
   rr_ag_trace_visit_t queue[RR_AUDIO_GRAPH_MAX_NODES];
   gboolean visited[RR_AUDIO_GRAPH_MAX_NODES] = {0};
   unsigned head = 0, tail = 0;
   queue[tail++] = (rr_ag_trace_visit_t){first, 0};
   visited[first] = TRUE;
   while (head < tail) {
      rr_ag_trace_visit_t at = queue[head++];
      if (at.node != first) {
         const rr_ag_view_node_t *node = &snapshot->nodes[at.node];
         /* Registered sockets are authoritative for typed nodes. */
         gboolean typed = FALSE;
         for (unsigned p = 0; p < snapshot->typed_port_count; ++p) {
            const rr_ag_view_port_t *port = &snapshot->typed_ports[p];
            if (port->node != at.node || port->output ||
                port->signal_type != RR_SIGNAL_PCM) continue;
            typed = TRUE;
            if (!port->rate_hz || port->rate_hz == rate_hz) {
               *result = (rr_ag_pcm_candidate_t){at.node, port->socket_id,
                                                  at.depth, TRUE};
               return true;
            }
         }
         if (!typed && node->type != RR_AG_SOURCE &&
             (node->rate_hz == rate_hz ||
              (!node->rate_hz && node->downstream_rate_hz == rate_hz))) {
            *result = (rr_ag_pcm_candidate_t){at.node, 0, at.depth, FALSE};
            return true;
         }
      }
      /* Both active and dormant saved PCM edges define the remembered
       * downstream topology. Control/PTT/number wiring never qualifies. */
      for (unsigned e = 0; e < snapshot->link_count; ++e) {
         const rr_ag_view_link_t *wire = &snapshot->links[e];
         if ((wire->kind != RR_AG_NORMAL && wire->kind != RR_AG_BYPASS) ||
             wire->src != at.node || wire->dst >= snapshot->node_count ||
             visited[wire->dst]) continue;
         visited[wire->dst] = TRUE;
         queue[tail++] = (rr_ag_trace_visit_t){wire->dst, at.depth + 1};
      }
      for (unsigned e = 0; e < snapshot->typed_wire_count; ++e) {
         const rr_ag_view_typed_wire_t *wire = &snapshot->typed_wires[e];
         if (wire->signal_type != RR_SIGNAL_PCM || wire->src != at.node ||
             wire->dst >= snapshot->node_count || visited[wire->dst]) continue;
         visited[wire->dst] = TRUE;
         queue[tail++] = (rr_ag_trace_visit_t){wire->dst, at.depth + 1};
      }
   }
   return false;
}

size_t rr_audio_graph_snapshot_walk(const rr_audio_graph_snapshot_t *snapshot, const char *start, bool upstream, unsigned max_depth, unsigned link_kind_mask,
                                    rr_ag_trace_visit_t *out, size_t capacity) {
   if (!snapshot || !start || !*start || !out || !capacity || snapshot->node_count > RR_AUDIO_GRAPH_MAX_NODES ||
       snapshot->link_count > RR_AUDIO_GRAPH_MAX_LINKS) {
      return 0;
   }
   unsigned first = snapshot->node_count;
   for (unsigned i = 0; i < snapshot->node_count; i++) {
      if (!strcmp(snapshot->nodes[i].id, start)) {
         first = i;
         break;
      }
   }
   if (first == snapshot->node_count) {
      return 0;
   }
   rr_ag_trace_visit_t queue[RR_AUDIO_GRAPH_MAX_NODES];
   gboolean visited[RR_AUDIO_GRAPH_MAX_NODES] = {0};
   unsigned head = 0, tail = 0;
   queue[tail++] = (rr_ag_trace_visit_t){first, 0};
   visited[first] = TRUE;
   size_t written = 0;
   while (head < tail) {
      rr_ag_trace_visit_t item = queue[head++];
      if (written < capacity) {
         out[written++] = item;
      }
      if (item.depth >= max_depth) {
         continue;
      }
      for (unsigned e = 0; e < snapshot->link_count; e++) {
         const rr_ag_view_link_t *link = &snapshot->links[e];
         if (link->inactive || (unsigned)link->kind > RR_AG_NUMBER ||
             !(link_kind_mask & (1u << link->kind))) {
            continue;
         }
         unsigned from = upstream ? link->dst : link->src;
         unsigned to = upstream ? link->src : link->dst;
         if (from != item.node || to >= snapshot->node_count || visited[to]) {
            continue;
         }
         visited[to] = TRUE;
         queue[tail++] = (rr_ag_trace_visit_t){to, item.depth + 1};
      }
      for (unsigned e = 0; e < snapshot->typed_wire_count &&
                           e < RR_AUDIO_GRAPH_MAX_TYPED_WIRES; e++) {
         const rr_ag_view_typed_wire_t *wire = &snapshot->typed_wires[e];
         rr_ag_link_type_t kind = wire->signal_type == RR_SIGNAL_PCM ? RR_AG_NORMAL :
                                  wire->signal_type == RR_SIGNAL_BOOL ? RR_AG_CONTROL :
                                  wire->signal_type == RR_SIGNAL_NUMBER ? RR_AG_NUMBER : RR_AG_TYPED;
         if (!(link_kind_mask & (1u << kind))) continue;
         unsigned from = upstream ? wire->dst : wire->src;
         unsigned to = upstream ? wire->src : wire->dst;
         if (from != item.node || to >= snapshot->node_count || visited[to])
            continue;
         visited[to] = TRUE;
         queue[tail++] = (rr_ag_trace_visit_t){to, item.depth + 1};
      }
   }
   return written;
}
