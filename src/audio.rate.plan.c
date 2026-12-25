// SPDX-License-Identifier: GPL-2.0-only
/* Pure PCM clock-domain planning; no DSP workers, UI or transport. */
#include <librustyrig/audio.graph.h>

/* This planner deliberately never mutates the canonical executable graph.
 * Rates are selected for flexible nodes as one connected clock domain where
 * possible, with mismatched PCM edges returned as implicit SRC boundaries.
 * Explicit SRC nodes retain distinct input/output rates and are never
 * optimized away. A running host must instantiate the returned plan. */
static guint32 planned_rate(unsigned bit) {
   return bit == RR_AG_RATE_16K ? 16000u
          : bit == RR_AG_RATE_441K ? 44100u
          : bit == RR_AG_RATE_48K ? 48000u : 0u;
}
static guint8 planned_mask(guint32 rate) {
   return rate == 16000u ? RR_AG_RATE_16K
          : rate == 44100u ? RR_AG_RATE_441K
          : rate == 48000u ? RR_AG_RATE_48K : 0;
}
static gboolean planned_pcm_link(const rr_ag_view_link_t *edge) {
   return edge && !edge->inactive &&
      (edge->kind == RR_AG_NORMAL || edge->kind == RR_AG_BYPASS);
}
bool rr_audio_graph_plan_rates(const rr_audio_graph_snapshot_t *topology,
                               const guint8 supported_rates[RR_AUDIO_GRAPH_MAX_NODES],
                               rr_ag_rate_plan_t *result) {
   if (!topology || !supported_rates || !result ||
       topology->node_count > RR_AUDIO_GRAPH_MAX_NODES ||
       topology->link_count > RR_AUDIO_GRAPH_MAX_LINKS)
      return false;
   rr_ag_rate_plan_t plan = {0};
   plan.node_count = topology->node_count;
   plan.link_count = topology->link_count;
   guint8 masks[RR_AUDIO_GRAPH_MAX_NODES] = {0};
   for (guint i = 0; i < plan.node_count; i++) {
      const rr_ag_view_node_t *node = &topology->nodes[i];
      const guint8 requested = supported_rates[i];
      if (requested & ~(RR_AG_RATE_16K | RR_AG_RATE_441K | RR_AG_RATE_48K))
         return false;
      /* A converter is a deliberate fixed clock boundary, even if its
       * internal rate change was previously configured by an operator. */
      if (node->resampling && node->rate_hz && node->downstream_rate_hz &&
          node->rate_hz != node->downstream_rate_hz) {
         if (requested) return false;
         if (node->rate_hz < 8000u || node->rate_hz > 192000u ||
             node->downstream_rate_hz < 8000u || node->downstream_rate_hz > 192000u)
            return false;
         plan.node_rate_hz[i] = node->downstream_rate_hz;
      } else {
         const guint32 fixed = node->downstream_rate_hz ? node->downstream_rate_hz : node->rate_hz;
         if (requested) {
            /* Only transparent processors can change their running clock.
             * Never retune capture devices, modems, terminal sinks or a
             * fixed-rate plugin because another consumer needs HQ. */
            if (node->type != RR_AG_PROCESSOR || node->resampling)
               return false;
            masks[i] = requested;
         } else {
            if (fixed && (fixed < 8000u || fixed > 192000u)) return false;
            /* Fixed PCM clocks need not be flexible DSP clock candidates. */
            plan.node_rate_hz[i] = fixed;
         }
      }
      if (masks[i]) {
         /* Prefer the highest supported clock on equivalent-cost paths. */
         guint8 high = masks[i] & RR_AG_RATE_48K ? RR_AG_RATE_48K
                     : masks[i] & RR_AG_RATE_441K ? RR_AG_RATE_441K
                                                   : RR_AG_RATE_16K;
         plan.node_rate_hz[i] = planned_rate(high);
      }
   }
   for (guint e = 0; e < plan.link_count; e++) {
      const rr_ag_view_link_t *edge = &topology->links[e];
      if (edge->src >= plan.node_count || edge->dst >= plan.node_count)
         return false;
      if (!planned_pcm_link(edge)) continue;
      /* Unknown clocks remain zero in the plan; only known clocks
       * participate in conversions in the final edge pass. */
   }
   /* Assign a whole connected group of rate-flexible processors first.
    * Independent one-at-a-time optimization gets trapped if two 48k
    * processors sit between 16k endpoints: neither can flip alone even
    * though flipping both removes two needless converters. */
   gboolean visited[RR_AUDIO_GRAPH_MAX_NODES] = {0};
   for (guint start = 0; start < plan.node_count; start++) {
      if (!supported_rates[start] || visited[start]) continue;
      guint queue[RR_AUDIO_GRAPH_MAX_NODES], head = 0, count = 0;
      queue[count++] = start;
      visited[start] = TRUE;
      guint8 common = masks[start];
      while (head < count) {
         guint n = queue[head++];
         common &= masks[n];
         for (guint e = 0; e < plan.link_count; e++) {
            const rr_ag_view_link_t *edge = &topology->links[e];
            if (!planned_pcm_link(edge)) continue;
            guint other = G_MAXUINT;
            if (edge->src == n) other = edge->dst;
            else if (edge->dst == n) other = edge->src;
            if (other < plan.node_count && supported_rates[other] &&
                !visited[other]) {
               visited[other] = TRUE;
               queue[count++] = other;
            }
         }
      }
      if (!common) continue; /* Incompatible capabilities need boundary SRC. */
      const guint32 candidates[] = {48000u, 44100u, 16000u};
      guint cost_best = G_MAXUINT;
      guint32 rate_best = 0;
      for (guint k = 0; k < G_N_ELEMENTS(candidates); k++) {
         const guint32 rate = candidates[k];
         if (!(common & planned_mask(rate))) continue;
         guint cost = 0;
         for (guint e = 0; e < plan.link_count; e++) {
            const rr_ag_view_link_t *edge = &topology->links[e];
            if (!planned_pcm_link(edge)) continue;
            gboolean a = FALSE, b = FALSE;
            for (guint m = 0; m < count; m++) {
               a |= edge->src == queue[m];
               b |= edge->dst == queue[m];
            }
            if (a == b) continue;
            const guint other = a ? edge->dst : edge->src;
            guint32 other_rate = plan.node_rate_hz[other];
            if (a && topology->nodes[other].resampling &&
                topology->nodes[other].rate_hz &&
                topology->nodes[other].downstream_rate_hz &&
                topology->nodes[other].rate_hz != topology->nodes[other].downstream_rate_hz)
               other_rate = topology->nodes[other].rate_hz;
            cost += rate != other_rate;
         }
         if (cost < cost_best) {
            cost_best = cost;
            rate_best = rate;
         }
      }
      if (rate_best)
         for (guint m = 0; m < count; m++)
            plan.node_rate_hz[queue[m]] = rate_best;
   }
   /* Greedy domain coalescing. Iterations monotonically reduce mismatched
    * edge count and never downgrade a fixed-rate node. The initial HQ
    * choice breaks equal-cost ties toward higher fidelity. */
   for (guint pass = 0; pass < plan.node_count; pass++) {
      gboolean changed = false;
      for (guint n = 0; n < plan.node_count; n++) {
         if (!supported_rates[n]) continue;
         guint best_cost = G_MAXUINT;
         guint32 best_rate = plan.node_rate_hz[n];
         const guint32 candidates[] = {48000u, 44100u, 16000u};
         for (guint c = 0; c < G_N_ELEMENTS(candidates); c++) {
            guint32 candidate = candidates[c];
            if (!(masks[n] & planned_mask(candidate))) continue;
            guint cost = 0;
            for (guint e = 0; e < plan.link_count; e++) {
               const rr_ag_view_link_t *edge = &topology->links[e];
               if (!planned_pcm_link(edge)) continue;
               if (edge->src == n) {
                  guint32 other = topology->nodes[edge->dst].resampling &&
                                  topology->nodes[edge->dst].rate_hz != topology->nodes[edge->dst].downstream_rate_hz &&
                                  topology->nodes[edge->dst].downstream_rate_hz
                                     ? topology->nodes[edge->dst].rate_hz : plan.node_rate_hz[edge->dst];
                  cost += candidate != other;
               } else if (edge->dst == n) {
                  cost += candidate != plan.node_rate_hz[edge->src];
               }
            }
            if (cost < best_cost) {
               best_cost = cost;
               best_rate = candidate;
            }
         }
         /* Prevent oscillating between equal-cost assignments. */
         guint previous_cost = 0;
         for (guint e = 0; e < plan.link_count; e++) {
            const rr_ag_view_link_t *edge = &topology->links[e];
            if (!planned_pcm_link(edge)) continue;
            if (edge->src == n) {
               guint32 other = topology->nodes[edge->dst].resampling &&
                               topology->nodes[edge->dst].rate_hz != topology->nodes[edge->dst].downstream_rate_hz &&
                               topology->nodes[edge->dst].downstream_rate_hz
                                  ? topology->nodes[edge->dst].rate_hz : plan.node_rate_hz[edge->dst];
               previous_cost += plan.node_rate_hz[n] != other;
            } else if (edge->dst == n) {
               previous_cost += plan.node_rate_hz[n] != plan.node_rate_hz[edge->src];
            }
         }
         if (best_cost < previous_cost) {
            plan.node_rate_hz[n] = best_rate;
            changed = true;
         }
      }
      if (!changed) break;
   }
   for (guint e = 0; e < plan.link_count; e++) {
      const rr_ag_view_link_t *edge = &topology->links[e];
      if (!planned_pcm_link(edge)) continue;
      guint32 source = plan.node_rate_hz[edge->src];
      const rr_ag_view_node_t *destination = &topology->nodes[edge->dst];
      guint32 target = destination->resampling && destination->rate_hz &&
                       destination->downstream_rate_hz &&
                       destination->rate_hz != destination->downstream_rate_hz
                          ? destination->rate_hz : plan.node_rate_hz[edge->dst];
      if (source && target && source != target) {
         plan.converter_input_hz[e] = source;
         plan.converter_output_hz[e] = target;
         plan.conversion_count++;
      }
   }
   *result = plan;
   return true;
}

