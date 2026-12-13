// SPDX-License-Identifier: GPL-2.0-only
/* Prepare before publishing: the host must call publish at a safe audio
 * buffer boundary and retire old objects after in-flight callbacks finish. */
#include <librustyrig/audio.graph.h>
#include <librustyrig/audio.engine.h>
#include <string.h>

struct rr_ag_rate_transition {
   rr_audio_graph_snapshot_t *compiled;
   gpointer processors[RR_AUDIO_GRAPH_MAX_NODES];
   rr_pcm_resampler_t *converters[RR_AUDIO_GRAPH_MAX_NODES];
   rr_ag_rate_release_processor_fn release_processor;
   gpointer prepare_user;
   gboolean published;
};
void rr_audio_graph_rate_transition_free(rr_ag_rate_transition_t *tx) {
   if (!tx) return;
   for (guint i = 0; i < RR_AUDIO_GRAPH_MAX_NODES; i++) {
      if (tx->processors[i] && tx->release_processor)
         tx->release_processor(tx->processors[i], tx->prepare_user);
      rr_pcm_resampler_free(tx->converters[i]);
   }
   g_free(tx->compiled);
   g_free(tx);
}
rr_ag_rate_transition_t *rr_audio_graph_rate_transition_prepare(
   const rr_audio_graph_snapshot_t *topology,
   const guint8 supported_rates[RR_AUDIO_GRAPH_MAX_NODES],
   rr_ag_rate_prepare_processor_fn prepare_processor,
   rr_ag_rate_release_processor_fn release_processor,
   gpointer user) {
   if (!topology || !supported_rates || (!!prepare_processor != !!release_processor))
      return NULL;
   rr_ag_rate_transition_t *tx = g_new0(rr_ag_rate_transition_t, 1);
   tx->compiled = g_new0(rr_audio_graph_snapshot_t, 1);
   tx->release_processor = release_processor;
   tx->prepare_user = user;
   rr_ag_rate_plan_t *plan = g_new0(rr_ag_rate_plan_t, 1);
   gboolean ok = rr_audio_graph_plan_rates(topology, supported_rates, plan) &&
                 rr_audio_graph_compile_rate_plan(topology, plan, tx->compiled);
   g_free(plan);
   if (!ok) {
      rr_audio_graph_rate_transition_free(tx);
      return NULL;
   }
   /* Instantiate replacement native-rate processors without touching the
    * old state. Never fake a successful rate upgrade if the host lacks the
    * matching DSP factory. */
   for (guint i = 0; i < topology->node_count; i++) {
      const rr_ag_view_node_t *old = &topology->nodes[i];
      const rr_ag_view_node_t *next = &tx->compiled->nodes[i];
      if (old->rate_hz == next->rate_hz &&
          old->downstream_rate_hz == next->downstream_rate_hz)
         continue;
      if (old->type != RR_AG_PROCESSOR || !prepare_processor ||
          !prepare_processor(old, next, user, &tx->processors[i]) ||
          !tx->processors[i]) {
         rr_audio_graph_rate_transition_free(tx);
         return NULL;
      }
   }
   for (guint i = topology->node_count; i < tx->compiled->node_count; i++) {
      const rr_ag_view_node_t *n = &tx->compiled->nodes[i];
      if (!n->resampling || !n->rate_hz || !n->downstream_rate_hz ||
          n->rate_hz == n->downstream_rate_hz) {
         rr_audio_graph_rate_transition_free(tx);
         return NULL;
      }
      tx->converters[i] = rr_pcm_resampler_new(n->rate_hz, n->downstream_rate_hz);
      if (!tx->converters[i]) {
         rr_audio_graph_rate_transition_free(tx);
         return NULL;
      }
   }
   return tx;
}
const rr_audio_graph_snapshot_t *rr_audio_graph_rate_transition_graph(
   const rr_ag_rate_transition_t *tx) {
   return tx ? tx->compiled : NULL;
}
gpointer rr_audio_graph_rate_transition_processor(const rr_ag_rate_transition_t *tx, guint index) {
   return tx && index < RR_AUDIO_GRAPH_MAX_NODES ? tx->processors[index] : NULL;
}
gpointer rr_audio_graph_rate_transition_converter(const rr_ag_rate_transition_t *tx, guint index) {
   return tx && index < RR_AUDIO_GRAPH_MAX_NODES ? tx->converters[index] : NULL;
}
bool rr_audio_graph_rate_transition_publish(rr_ag_rate_transition_t *tx,
                                             rr_ag_rate_publish_fn publish, gpointer user) {
   if (!tx || tx->published || !publish || !publish(tx->compiled, tx, user))
      return false;
   tx->published = TRUE;
   return true;
}
