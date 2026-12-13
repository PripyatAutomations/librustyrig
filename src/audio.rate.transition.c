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
   int16_t *mono_input[RR_AUDIO_GRAPH_MAX_NODES];
   int16_t *mono_output[RR_AUDIO_GRAPH_MAX_NODES];
   size_t mono_output_capacity[RR_AUDIO_GRAPH_MAX_NODES];
   rr_ag_rate_release_processor_fn release_processor;
   gpointer prepare_user;
   gboolean published;
   gint refs; /* A published executor retains its own lifetime reference. */
};
rr_ag_rate_transition_t *rr_audio_graph_rate_transition_ref(rr_ag_rate_transition_t *tx) {
   if (tx) g_atomic_int_inc(&tx->refs);
   return tx;
}
void rr_audio_graph_rate_transition_free(rr_ag_rate_transition_t *tx) {
   if (!tx || !g_atomic_int_dec_and_test(&tx->refs)) return;
   for (guint i = 0; i < RR_AUDIO_GRAPH_MAX_NODES; i++) {
      if (tx->processors[i] && tx->release_processor)
         tx->release_processor(tx->processors[i], tx->prepare_user);
      rr_pcm_resampler_free(tx->converters[i]);
      g_free(tx->mono_input[i]);
      g_free(tx->mono_output[i]);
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
   tx->refs = 1;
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
      /* Preallocate conversion scratch away from the PCM callback. A
       * 20 ms 48k chunk is 960 frames; the bound also covers larger
       * bounded producer packets and 16 -> 48 kHz upsampling. */
      tx->mono_output_capacity[i] =
         rr_pcm_resampler_output_bound(tx->converters[i], 2048);
      if (!tx->mono_output_capacity[i]) {
         rr_audio_graph_rate_transition_free(tx);
         return NULL;
      }
      tx->mono_input[i] = g_try_malloc_n(2048 * 2, sizeof(int16_t));
      tx->mono_output[i] =
         g_try_malloc_n(tx->mono_output_capacity[i] * 2, sizeof(int16_t));
      if (!tx->mono_input[i] || !tx->mono_output[i]) {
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
bool rr_audio_graph_rate_transition_convert(rr_ag_rate_transition_t *tx,
                                              guint node_index,
                                              const int16_t *input, size_t frames,
                                              unsigned channels, int16_t *output,
                                              size_t capacity, size_t *produced) {
   if (produced) *produced = 0;
   if (!tx || !produced || !input || !output ||
       node_index >= RR_AUDIO_GRAPH_MAX_NODES || !frames || frames > 2048 ||
       (channels != 1 && channels != 2) || output == input ||
       !tx->converters[node_index])
      return false;
   rr_pcm_resampler_t *converter = tx->converters[node_index];
   const size_t bound = rr_pcm_resampler_output_bound(converter, frames);
   if (!bound || capacity < bound || bound > tx->mono_output_capacity[node_index])
      return false;
   const int16_t *stereo_in = input;
   int16_t *stereo_out = output;
   if (channels == 1) {
      int16_t *expanded = tx->mono_input[node_index];
      if (!expanded || !tx->mono_output[node_index]) return false;
      for (size_t i = 0; i < frames; i++)
         expanded[2 * i] = expanded[2 * i + 1] = input[i];
      stereo_in = expanded;
      stereo_out = tx->mono_output[node_index];
   }
   if (!rr_pcm_resampler_process(converter, stereo_in, frames,
                                 stereo_out, bound, produced))
      return false;
   if (channels == 1)
      for (size_t i = 0; i < *produced; i++)
         output[i] = stereo_out[2 * i];
   return true;
}
bool rr_audio_graph_rate_transition_publish(rr_ag_rate_transition_t *tx,
                                             rr_ag_rate_publish_fn publish, gpointer user) {
   if (!tx || tx->published || !publish || !publish(tx->compiled, tx, user))
      return false;
   tx->published = TRUE;
   return true;
}
