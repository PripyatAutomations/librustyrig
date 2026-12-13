// SPDX-License-Identifier: GPL-2.0-only
/* Prepare negotiated PCM topology as a separate value. No running DSP
 * objects, audio callbacks, PTT paths or saved graph are mutated. */
#include <librustyrig/audio.graph.h>
#include <string.h>

static gboolean pcm_link(const rr_ag_view_link_t *e) {
   return e->kind == RR_AG_NORMAL || e->kind == RR_AG_BYPASS;
}
static guint32 input_clock(const rr_ag_view_node_t *n) {
   return n->rate_hz;
}
static guint32 output_clock(const rr_ag_view_node_t *n) {
   return n->resampling && n->downstream_rate_hz ?
      n->downstream_rate_hz : n->rate_hz;
}
bool rr_audio_graph_compile_rate_plan(const rr_audio_graph_snapshot_t *topology,
                                      const rr_ag_rate_plan_t *plan,
                                      rr_audio_graph_snapshot_t *compiled) {
   if (!topology || !plan || !compiled || topology == compiled ||
       plan->node_count != topology->node_count ||
       plan->link_count != topology->link_count ||
       topology->node_count > RR_AUDIO_GRAPH_MAX_NODES ||
       topology->link_count > RR_AUDIO_GRAPH_MAX_LINKS ||
       topology->typed_port_count > RR_AUDIO_GRAPH_MAX_TYPED_PORTS ||
       topology->typed_wire_count > RR_AUDIO_GRAPH_MAX_TYPED_WIRES ||
       plan->conversion_count > RR_AUDIO_GRAPH_MAX_NODES - plan->node_count ||
       plan->conversion_count > RR_AUDIO_GRAPH_MAX_LINKS - plan->link_count)
      return false;

   rr_audio_graph_snapshot_t *candidate = g_new0(rr_audio_graph_snapshot_t, 1);
   memcpy(candidate, topology, sizeof(*candidate));
   guint32 conversions = 0;
   gboolean valid = TRUE;
   for (guint i = 0; i < plan->node_count; i++) {
      rr_ag_view_node_t *n = &candidate->nodes[i];
      const guint32 chosen = plan->node_rate_hz[i];
      const gboolean explicit_src = n->resampling && n->downstream_rate_hz &&
                                    n->rate_hz && n->downstream_rate_hz != n->rate_hz;
      if ((!chosen && n->rate_hz) ||
          (n->type == RR_AG_SOURCE && n->rate_hz && n->rate_hz != chosen) ||
          (n->type == RR_AG_SINK && n->rate_hz && n->rate_hz != chosen) ||
          (explicit_src && n->downstream_rate_hz != chosen)) {
         valid = FALSE;
         break;
      }
      if (!explicit_src && chosen) {
         n->rate_hz = chosen;
         n->downstream_rate_hz = 0;
         n->resampling = FALSE;
      }
      if (chosen) n->rate_requested = TRUE;
   }
   for (guint i = 0; valid && i < plan->link_count; i++) {
      rr_ag_view_link_t *e = &candidate->links[i];
      if (e->src >= plan->node_count || e->dst >= plan->node_count) {
         valid = FALSE;
         break;
      }
      if (!pcm_link(e)) {
         if (plan->converter_input_hz[i] || plan->converter_output_hz[i])
            valid = FALSE;
         continue;
      }
      const guint32 source = output_clock(&candidate->nodes[e->src]);
      const guint32 dest = input_clock(&candidate->nodes[e->dst]);
      const guint32 from = plan->converter_input_hz[i];
      const guint32 to = plan->converter_output_hz[i];
      if ((!!from != !!to) ||
          (from && (!source || !dest || source != from || dest != to || from == to)) ||
          (!from && source && dest && source != dest)) {
         valid = FALSE;
         break;
      }
      if (!from) continue;

      /* Use stable endpoint identities plus pin masks. A collision rejects
       * the plan; it never silently merges two independent PCM histories. */
      const rr_ag_view_node_t *src_node = &candidate->nodes[e->src];
      const rr_ag_view_node_t *dst_node = &candidate->nodes[e->dst];
      char key[192], id[64];
      g_snprintf(key, sizeof(key), "%s>%s/%u/%u/%u",
                 src_node->id, dst_node->id,
                 e->src_channels, e->dst_channels, (unsigned)e->kind);
      g_snprintf(id, sizeof(id), "auto.resample.%08x", g_str_hash(key));
      for (guint j = 0; j < candidate->node_count; j++)
         if (!strcmp(candidate->nodes[j].id, id)) valid = FALSE;
      if (!valid) break;
      const guint idx = candidate->node_count++;
      rr_ag_view_node_t *converter = &candidate->nodes[idx];
      *converter = (rr_ag_view_node_t){0};
      g_strlcpy(converter->id, id, sizeof(converter->id));
      converter->type = RR_AG_PROCESSOR;
      converter->input_policy = RR_AG_INPUT_SINGLE;
      converter->health = RR_AG_STARTING; /* no execution has been started */
      converter->rate_hz = from;
      converter->downstream_rate_hz = to;
      converter->rate_requested = TRUE;
      converter->resampling = TRUE;
      converter->channels = src_node->channels ? src_node->channels : 1;
      converter->sample_format = src_node->sample_format;
      converter->read_only = TRUE;
      g_snprintf(converter->rig, sizeof(converter->rig), "Auto SRC: %u -> %u Hz", from, to);
      rr_ag_view_link_t next = *e;
      next.src = idx;
      next.src_channels = e->dst_channels;
      next.channels = next.src_channels;
      e->dst = idx;
      e->dst_channels = e->src_channels;
      candidate->links[candidate->link_count++] = next;
      conversions++;
   }
   if (conversions != plan->conversion_count) valid = FALSE;
   if (valid) memcpy(compiled, candidate, sizeof(*compiled));
   g_free(candidate);
   return valid;
}
