//      This is part of rustyrig-fw. https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
/* Thread-owned 20 ms PCM mixer; no GTK main-context or GStreamer calls. The sink callback must own its output endpoint independently of GTK and fwdsp's process
 * registry. */
#include <librustyrig/audio.engine.h>
#include <string.h>
#include <math.h>
/* Channel views carry one physical signal, not a stereo cable. */
bool rr_pcm_channel_view_interleaved_s16(rr_pcm_channel_view_s16_t *out,
                                          const int16_t *interleaved,
                                          unsigned channels, unsigned channel) {
   if (!out || !interleaved || !channels || channels > RR_AUDIO_MAX_DEVICE_CHANNELS ||
       channel >= channels)
      return false;
   out->samples = interleaved + channel;
   out->stride = channels;
   return true;
}
bool rr_pcm_channel_copy_s16(int16_t *output, const rr_pcm_channel_view_s16_t *source,
                             size_t frames) {
   if (!output || !source || !source->samples || !source->stride ||
       frames > SIZE_MAX / source->stride || frames > SIZE_MAX / sizeof(*output))
      return false;
   for (size_t i = 0; i < frames; i++)
      output[i] = source->samples[i * source->stride];
   return true;
}
bool rr_pcm_channels_mix_views_s16(int16_t *output, size_t frames,
                                    unsigned output_channels,
                                    const rr_pcm_channel_mix_edge_s16_t *edges,
                                    size_t edge_count) {
   if (!output || !output_channels || output_channels > RR_AUDIO_MAX_DEVICE_CHANNELS ||
       (edge_count && !edges) ||
       frames > SIZE_MAX / (output_channels * sizeof(*output)))
      return false;
   for (size_t e = 0; e < edge_count; e++) {
      const rr_pcm_channel_mix_edge_s16_t *edge = &edges[e];
      if (!edge->samples || !edge->stride ||
          edge->sink_channel >= output_channels || edge->gain_percent > 200 ||
          frames > SIZE_MAX / edge->stride || edge->samples == output)
         return false;
   }
   /* Accumulate in 64-bit and clip once. No temporary buffer, heap work,
    * or channel coupling; a second edge to the same sink is explicit fan-in. */
   for (size_t f = 0; f < frames; f++) {
      for (unsigned ch = 0; ch < output_channels; ch++) {
         int64_t sum = 0;
         for (size_t e = 0; e < edge_count; e++) {
            const rr_pcm_channel_mix_edge_s16_t *edge = &edges[e];
            if (edge->sink_channel == ch)
               sum += (int64_t)edge->samples[f * edge->stride] * edge->gain_percent;
         }
         int64_t rounded = sum >= 0 ? (sum + 50) / 100 : (sum - 50) / 100;
         output[f * output_channels + ch] =
            (int16_t)CLAMP(rounded, INT16_MIN, INT16_MAX);
      }
   }
   return true;
}
/* A channel edge is a topological connection, not an implicit speaker
 * downmix. Keep this routine headless so rrclient and rrserver share it. */
bool rr_audio_channels_mix_s16(int16_t *output, size_t frames, unsigned sink_channels, const rr_audio_channel_edge_t *edges, size_t edge_count) {
   if (!output || !sink_channels || sink_channels > RR_AUDIO_MAX_DEVICE_CHANNELS || (edge_count && !edges) ||
       frames > SIZE_MAX / (sink_channels * sizeof(int16_t))) {
      return false;
   }
   for (size_t e = 0; e < edge_count; e++) {
      const rr_audio_channel_edge_t *edge = &edges[e];
      if (!edge->pcm || (!edge->source_channels || edge->source_channels > RR_AUDIO_MAX_DEVICE_CHANNELS) || edge->source_channel >= edge->source_channels ||
          edge->sink_channel >= sink_channels || edge->gain_percent > 200 || (frames && edge->pcm == output)) {
         return false;
      }
   }
   memset(output, 0, frames * sink_channels * sizeof(int16_t));
   /* Accumulate and clip only once, so fan-in is independent of edge order.
    * Saturating on each edge would distort otherwise-cancelling sources. */
   for (size_t f = 0; f < frames; f++) {
      for (unsigned ch = 0; ch < sink_channels; ch++) {
         int64_t sum = 0;
         for (size_t e = 0; e < edge_count; e++) {
            const rr_audio_channel_edge_t *edge = &edges[e];
            if (edge->sink_channel == ch) {
               sum += (int64_t)edge->pcm[f * edge->source_channels + edge->source_channel] * (int64_t)edge->gain_percent;
            }
         }
         int64_t rounded = sum >= 0 ? (sum + 50) / 100 : (sum - 50) / 100;
         output[f * sink_channels + ch] = (int16_t)CLAMP(rounded, INT16_MIN, INT16_MAX);
      }
   }
   return true;
}
bool rr_pcm_pack_transport_s16(int16_t *output, const int16_t *stereo,
                               size_t frames, unsigned mask) {
   if (!output || !stereo || output == stereo || !mask || (mask & ~3u) ||
       frames > SIZE_MAX / (2u * sizeof(int16_t)))
      return false;
   if (mask == 3u) {
      memcpy(output, stereo, frames * 2u * sizeof(int16_t));
   } else {
      const unsigned lane = mask == 2u ? 1u : 0u;
      for (size_t i = 0; i < frames; i++)
         output[i] = stereo[2u * i + lane];
   }
   return true;
}

bool rr_audio_channels_capture_lane_s16(int16_t *output, const int16_t *stereo, size_t frames, unsigned channel) {
   if (!output || !stereo || channel > 1 || frames > SIZE_MAX / (2u * sizeof(int16_t)) || output == stereo) {
      return false;
   }
   for (size_t i = 0; i < frames; i++) {
      const int16_t sample = stereo[i * 2u + channel];
      output[i * 2u] = sample;
      output[i * 2u + 1u] = sample;
   }
   return true;
}
#define AUDIO_RATE 16000u
#define AUDIO_BLOCK 320u
#define AUDIO_MAX_RATE 48000u
#define AUDIO_MAX_BLOCK (AUDIO_MAX_RATE / 50u)
#define AUDIO_CAPACITY 16000u /* 333ms at 48k; >=300ms for bursty RX jitter */
#define PCM_FIR_TAPS 32u
#define PCM_FIR_PHASES 256u
#define PCM_HISTORY 64u
#define AUDIO_PERIOD_US 20000
/* Per-producer-thread scratch avoids allocating a 48 KiB capture buffer
 * every 20 ms. Nested dispatches use temporary storage instead of
 * clobbering an outer conversion's captured samples. */
typedef struct {
   bool busy;
   int16_t pcm[AUDIO_CAPACITY * 2];
} pcm_fanout_scratch_t;
/* Filter *history* is inexpensive to replicate, while recomputing FIR
 * output for each sink is not. A follower can take over conversion when
 * the previous leader is disconnected without losing phase continuity. */
typedef struct {
   uint64_t received;
   double source_position;
   float history[PCM_HISTORY * 2];
} pcm_fanout_state_t;
static GPrivate pcm_fanout_tls = G_PRIVATE_INIT(g_free);
/* The 320+ms queue ceiling permits network-only jitter targets up to 300ms.
 * Normal hardware and finite PCM still start at 80ms, and adaptive room
 * RX delay grows only after actual underrun. Never conceal a missing
 * graph route or use this buffer on a TX mixer. */
#define AUDIO_FADE_IN 64u
typedef struct {
   rr_audio_osc_config_t config;
   double phase; /* Cycles, shared by I and Q; never reset on parameter change. */
} oscillator_t;
typedef struct stream {
   struct stream *next;
   char *id;
   char route;
   bool muted;
   rr_pcm_stream_format_t source_format;
   int16_t samples[AUDIO_CAPACITY * 2]; /* interleaved L/R, count is frames */
   float history[PCM_HISTORY * 2];      /* producer-side resampler source history */
   float *fir;                          /* 256 phases x 32 taps, allocated on registration */
   uint64_t received;
   /* Most recent accepted source sample before resampling or gains.
    * A voltmeter is a read-only graph probe; it never consumes PCM. */
   float meter_last[2];
   gint64 meter_updated_us;
   bool meter_probe;
   uint64_t dropped_frames, starvation_events;
   /* Accumulate per-source health independently of the 10s engine totals.
    * Only the control thread reads/resets these; the mixer lock protects
    * every increment and snapshot. */
   uint64_t health_underruns, health_rebuffers, health_starves, health_drops;
   double source_position;
   /* A batched source push converts once and copies output-clock PCM to
    * independent destination queues. These fields are producer-only under
    * the engine lock and are never retained between calls. */
   int16_t *fanout_capture;
   size_t fanout_count, fanout_limit;
   size_t head, count;
   size_t queue_min_frames, queue_max_frames;
   bool queue_range_valid;
   bool primed, ever_primed, starved, finishing;
   unsigned fade_in;
   unsigned jitter_target_blocks, jitter_min_blocks, jitter_max_blocks;
   unsigned jitter_stable_blocks;
   double input_gain[2];
   double input_db[2];
} stream_t;
struct rr_audio_engine {
   GMutex lock;
   uint32_t sample_rate_hz;
   size_t block_frames;
   GThread *thread;
   bool running;
   bool idle_output; /* device sinks require a continuous silent PCM clock */
   stream_t *streams;
   oscillator_t oscillators[RR_AUDIO_OSC_MAX];
   rr_audio_output_fn output;
   rr_audio_output_channels_fn output_channels;
   void *user;
   rr_audio_output_fn pre_gain_tap;
   void *pre_gain_user;
   rr_audio_engine_stats_t stats;
   uint64_t lifetime_in, lifetime_out, lifetime_drops, lifetime_starves;
   int gain[2];
   double mix_gain[2], sink_gain[2];
   double mix_db[2], sink_db[2];
};
/* O(1) accounting under the existing mixer lock; no allocations, changes
 * to buffering thresholds, or additional threads. */
static void stream_queue_observe(stream_t *s) {
   if (!s->queue_range_valid) {
      s->queue_min_frames = s->queue_max_frames = s->count;
      s->queue_range_valid = true;
   } else {
      s->queue_min_frames = MIN(s->queue_min_frames, s->count);
      s->queue_max_frames = MAX(s->queue_max_frames, s->count);
   }
}
static stream_t *find_stream(rr_audio_engine_t *e, const char *id) {
   for (stream_t *s = e->streams; s; s = s->next) {
      if (!strcmp(s->id, id)) {
         return s;
      }
   }

   return NULL;
}

/* All per-stream state lives under e->lock; the output callback runs only after the lock is released. Never wait on fwdsp or GTK under this lock. */
static void tick(rr_audio_engine_t *e, int16_t *stereo, bool *active, unsigned *channel_mask) {
   const size_t block = e->block_frames;
   /* Analysis/recording take raw routed PCM before per-port trims and master gain. Only the speaker mix consumes input gain adjustments. */
   int32_t raw_accum[AUDIO_MAX_BLOCK * 2] = {0};
   int32_t accum[AUDIO_MAX_BLOCK * 2] = {0};
   *active = false;
   *channel_mask = 0;
   g_mutex_lock(&e->lock);

   for (stream_t *s = e->streams; s; s = s->next) {
      if (s->route == 'M' || s->muted) {
         s->count = s->head = 0;
         s->primed = s->ever_primed = s->starved = false;
         continue;
      }
      /* Registration alone is not audio activity. In particular, an idle
       * rig with a stream but no PCM must not invoke its encoder sink. */
      if (s->finishing && !s->count) {
         continue; /* A completed finite stream is not a starved live source. */
      }
      if (!s->primed && s->finishing && s->count) {
         s->primed = true; /* EOF must not require another 80 ms of input. */
      }

      if (!s->primed) {
         /* Require an 80 ms cushion both at start and after starvation. The old 20 ms recovery threshold immediately exhausted on bursty PCM arrivals, causing
          * repeating short silences even with an on-time mixer clock. */
         size_t threshold = (s->jitter_target_blocks ? s->jitter_target_blocks : 4u) * block;

         if (s->count < threshold) {
            /* Don't mislabel a receiver's initial startup as a dropout. Count subsequent silence separately from the audio clock. */
            if (s->ever_primed) {
               e->stats.underrun_blocks++;
               s->health_underruns++;
               e->stats.rebuffer_blocks++;
               s->health_rebuffers++;

               if (!s->starved) {
                  e->stats.starvation_events++;
                  s->starvation_events++;
                  s->health_starves++;
                  e->lifetime_starves++;
               }
               s->starved = true;
            } else if (s->count && !s->finishing) {
               e->stats.startup_blocks++;
            }
            continue;
         }
         s->primed = s->ever_primed = true;
         s->starved = false;
         s->jitter_stable_blocks = 0;
         s->fade_in = AUDIO_FADE_IN;
      }

      stream_queue_observe(s); /* Highest backlog before this tick. */
      size_t take = MIN(s->count, block);
      if (take > 0) {
         *active = true;
         *channel_mask |= s->route == 'L' ? 1u : s->route == 'R' ? 2u : 3u;
      }

      if (take < block && !s->finishing) {
         e->stats.underrun_blocks++;
         s->health_underruns++;

         if (!s->starved) {
            e->stats.starvation_events++;
            s->starvation_events++;
            s->health_starves++;
            e->lifetime_starves++;
         }
         s->starved = true;
         s->primed = false; /* Refill before resuming, rather than sputtering. */
         if (s->jitter_target_blocks) {
            s->jitter_target_blocks = MIN(s->jitter_target_blocks + 2u, s->jitter_max_blocks);
            s->jitter_stable_blocks = 0;
         }
      }

      for (size_t i = 0; i < take; i++) {
         size_t index = 2 * ((s->head + i) % AUDIO_CAPACITY);
         int32_t left_sample = s->samples[index];
         int32_t right_sample = s->samples[index + 1];
         int32_t fade = AUDIO_FADE_IN;

         if (s->fade_in) {
            fade = AUDIO_FADE_IN - s->fade_in;
            s->fade_in--;
         }

         if (take < block && take > 1 && i >= take - MIN(take, AUDIO_FADE_IN)) {
            fade = fade * (int32_t)(take - i - 1) / (int32_t)MIN(take, AUDIO_FADE_IN);
         }
         left_sample = left_sample * fade / (int32_t)AUDIO_FADE_IN;
         right_sample = right_sample * fade / (int32_t)AUDIO_FADE_IN;

         if (s->route != 'R') {
            raw_accum[2 * i] += left_sample;
            accum[2 * i] += (int32_t)(left_sample * s->input_gain[0]);
         }

         if (s->route != 'L') {
            raw_accum[2 * i + 1] += right_sample;
            accum[2 * i + 1] += (int32_t)(right_sample * s->input_gain[1]);
         }
      }

      s->head = (s->head + take) % AUDIO_CAPACITY;
      s->count -= take;
      stream_queue_observe(s); /* Lowest remaining buffer after consumption. */
      /* A minute without starvation is not evidence of a stable network.
       * Hold each recovery threshold for five uninterrupted minutes before
       * reducing it by 20 ms. Do not discard queued PCM to lower latency.
       * This changes only streams with an explicit network jitter policy. */
      if (s->jitter_target_blocks && s->primed && !s->finishing && take == block) {
         if (++s->jitter_stable_blocks >= 15000u) {
            if (s->jitter_target_blocks > s->jitter_min_blocks) {
               s->jitter_target_blocks--;
            }
            s->jitter_stable_blocks = 0;
         }
      }

      if (!s->count && s->finishing) {
         s->primed = false;
      }
   }

   e->stats.blocks++;
   if (*active) e->lifetime_out += block;
   int left = e->gain[0], right = e->gain[1];
   double mix_gain[2] = {e->mix_gain[0], e->mix_gain[1]};
   double sink_gain[2] = {e->sink_gain[0], e->sink_gain[1]};
   rr_audio_output_fn tap = e->pre_gain_tap;
   void *tap_user = e->pre_gain_user;
   g_mutex_unlock(&e->lock);

   /* Analysis and recording must never inherit input trims or RX listening gain. Clip the raw sum for taps, and independently gain the speaker mix. The tap
    * runs outside the engine lock like the speaker callback. */
   int16_t before_gain[AUDIO_MAX_BLOCK * 2];

   for (size_t i = 0; i < block * 2; i++) {
      before_gain[i] = (int16_t)CLAMP(raw_accum[i], INT16_MIN, INT16_MAX);
   }

   if (*active && tap) {
      tap(before_gain, block, tap_user);
   }

   for (size_t i = 0; i < block * 2; i++) {
      /* Mixer output trim and sink input trim are independent and do not affect the pre-listening-gain recording/analysis tap. */
      double port_gain = mix_gain[i & 1] * sink_gain[i & 1];
      double scaled = (double)accum[i] * port_gain * ((i & 1) ? right : left) / 100.;
      stereo[i] = (int16_t)CLAMP(scaled, INT16_MIN, INT16_MAX);
   }
}

static gpointer audio_thread(gpointer data) {
   rr_audio_engine_t *e = data;
   gint64 deadline = g_get_monotonic_time() + AUDIO_PERIOD_US;

   for (;;) {
      gint64 now = g_get_monotonic_time();

      if (now < deadline) {
         g_usleep((gulong)(deadline - now));
      }
      now = g_get_monotonic_time();
      g_mutex_lock(&e->lock);
      bool running = e->running;
      bool idle_output = e->idle_output;

      if (now - deadline >= 5000) {
         e->stats.late_ticks++;
         e->stats.max_late_us = MAX(e->stats.max_late_us, (uint64_t)(now - deadline));
      }
      uint64_t elapsed = now > deadline ? (uint64_t)(now - deadline) / AUDIO_PERIOD_US : 0;
      e->stats.skipped_blocks += elapsed;
      g_mutex_unlock(&e->lock);

      if (!running) {
         break;
      }
      deadline += (elapsed + 1) * AUDIO_PERIOD_US;
      int16_t pcm[AUDIO_MAX_BLOCK * 2];
      bool active;
      unsigned channel_mask;
      tick(e, pcm, &active, &channel_mask);

      if (active || idle_output) {
         if (e->output_channels)
            e->output_channels(pcm, e->block_frames, channel_mask, e->user);
         else if (e->output)
            e->output(pcm, e->block_frames, e->user);
      }
   }

   return NULL;
}

rr_audio_engine_t *rr_audio_engine_new_rate(uint32_t rate, rr_audio_output_fn fn, void *user) {
   /* This engine's output rate is immutable. Additional source rates must be converted before entering its bounded input queues. */
   if (rate != 16000u && rate != 44100u && rate != 48000u) {
      return NULL;
   }
   rr_audio_engine_t *e = g_new0(rr_audio_engine_t, 1);
   g_mutex_init(&e->lock);
   e->sample_rate_hz = rate;
   e->block_frames = rate / 50u; /* 20 ms at either supported clock */
   e->gain[0] = e->gain[1] = 100;
   e->mix_gain[0] = e->mix_gain[1] = 1.;
   e->sink_gain[0] = e->sink_gain[1] = 1.;
   e->output = fn;
   e->user = user;

   return e;
}

rr_audio_engine_t *rr_audio_engine_new_rate_channels(uint32_t rate,
                                                    rr_audio_output_channels_fn fn,
                                                    void *user) {
   if (!fn) return NULL;
   rr_audio_engine_t *e = rr_audio_engine_new_rate(rate, NULL, user);
   if (e) e->output_channels = fn;
   return e;
}

rr_audio_engine_t *rr_audio_engine_new(rr_audio_output_fn fn, void *user) {
   return rr_audio_engine_new_rate(AUDIO_RATE, fn, user);
}

uint32_t rr_audio_engine_sample_rate(const rr_audio_engine_t *e) {
   return e ? e->sample_rate_hz : 0;
}

void rr_audio_engine_set_idle_output(rr_audio_engine_t *e, bool enabled) {
   if (!e) {
      return;
   }
   g_mutex_lock(&e->lock);
   e->idle_output = enabled;
   g_mutex_unlock(&e->lock);
}
void rr_audio_engine_set_pre_gain_tap(rr_audio_engine_t *e, rr_audio_output_fn tap, void *user) {
   if (!e) {
      return;
   }
   g_mutex_lock(&e->lock);
   e->pre_gain_tap = tap;
   e->pre_gain_user = user;
   g_mutex_unlock(&e->lock);
}

bool rr_audio_engine_start(rr_audio_engine_t *e) {
   if (!e) {
      return false;
   }
   g_mutex_lock(&e->lock);

   if (e->thread) {
      g_mutex_unlock(&e->lock);

      return true;
   }
   e->running = true;
   e->thread = g_thread_try_new("rr-audio", audio_thread, e, NULL);

   if (!e->thread) {
      e->running = false;
   }
   bool ok = e->thread != NULL;
   g_mutex_unlock(&e->lock);

   return ok;
}

void rr_audio_engine_stop(rr_audio_engine_t *e) {
   if (!e) {
      return;
   }
   g_mutex_lock(&e->lock);
   e->running = false;
   GThread *thread = e->thread;
   e->thread = NULL;
   g_mutex_unlock(&e->lock);

   if (thread) {
      g_thread_join(thread);
   }
}

void rr_audio_engine_free(rr_audio_engine_t *e) {
   if (!e) {
      return;
   }
   rr_audio_engine_stop(e);
   stream_t *s = e->streams;
   while (s) {
      stream_t *next = s->next;
      g_free(s->id);
      g_free(s->fir);
      g_free(s);
      s = next;
   }
   g_mutex_clear(&e->lock);
   g_free(e);
}

bool rr_audio_engine_osc_set(rr_audio_engine_t *e, unsigned slot, const rr_audio_osc_config_t *cfg) {
   if (!e || !cfg || slot < 1 || slot > RR_AUDIO_OSC_MAX) {
      return false;
   }
   /* Deleting a generator may supply a zeroed configuration. */
   if (cfg->active && (!isfinite(cfg->frequency_hz) || cfg->frequency_hz < 0. || cfg->frequency_hz >= 48000. * .45 || !isfinite(cfg->level_db) ||
                       cfg->level_db < -90. || cfg->level_db > 0. || cfg->waveform > 3 || !strchr("MIQS", cfg->route) || !cfg->route)) {
      return false;
   }
   g_mutex_lock(&e->lock);
   e->oscillators[slot - 1].config = *cfg;
   if (!cfg->active) {
      e->oscillators[slot - 1].phase = 0.;
   }
   g_mutex_unlock(&e->lock);
   return true;
}
/* Pull-based oscillator source: no implicit playback, TX or PTT. A consumer
 * chooses when/how many frames to request and where to connect the I/Q pins.
 * Returning interleaved I,Q allows independent downstream audio connections.
 */
/* Generate a time interval from an immutable starting phase.  Multiple
 * sinks share the same oscillator timeline, never duplicate its advancement. */
static void osc_render_samples(const rr_audio_osc_config_t *cfg, double phase, uint32_t rate, int16_t *iq, size_t frames) {
   const double step = cfg->frequency_hz / (double)rate;
   const double amplitude = 32767. * pow(10., cfg->level_db / 20.);
   for (size_t j = 0; j < frames; j++) {
      double qphase = phase + .25;
      if (qphase >= 1.) {
         qphase -= 1.;
      }
      double in, quad;
      switch (cfg->waveform) {
         case 1:
            in = phase < .5 ? 1. : -1.;
            quad = qphase < .5 ? 1. : -1.;
            break;
         case 2:
            in = 1. - 4. * fabs(phase - .5);
            quad = 1. - 4. * fabs(qphase - .5);
            break;
         case 3:
            in = 2. * phase - 1.;
            quad = 2. * qphase - 1.;
            break;
         default:
            in = sin(2. * G_PI * phase);
            quad = sin(2. * G_PI * qphase);
            break;
      }
      iq[2 * j] = (int16_t)lrint(amplitude * in);
      iq[2 * j + 1] = (int16_t)lrint(amplitude * quad);
      phase += step;
      if (phase >= 1.) {
         phase -= floor(phase);
      }
   }
}
bool rr_audio_engine_osc_render_rate(rr_audio_engine_t *e, unsigned slot, uint32_t rate_hz, int16_t *iq, size_t frames) {
   if (!e || !iq || !frames || frames > 4096 || slot < 1 || slot > RR_AUDIO_OSC_MAX || (rate_hz != 16000 && rate_hz != 44100 && rate_hz != 48000)) {
      return false;
   }
   g_mutex_lock(&e->lock);
   oscillator_t *osc = &e->oscillators[slot - 1];
   const rr_audio_osc_config_t cfg = osc->config;
   if (!cfg.active || cfg.frequency_hz >= rate_hz * .45) {
      g_mutex_unlock(&e->lock);
      return false;
   }
   osc_render_samples(&cfg, osc->phase, rate_hz, iq, frames);
   osc->phase = fmod(osc->phase + cfg.frequency_hz * ((double)frames / (double)rate_hz), 1.);
   g_mutex_unlock(&e->lock);
   return true;
}
/* One 20-ms phase interval for both 16k and HQ destinations. */
bool rr_audio_engine_osc_render_dual(rr_audio_engine_t *e, unsigned slot, int16_t *low, int16_t *high, uint32_t high_rate) {
   if (!e || slot < 1 || slot > RR_AUDIO_OSC_MAX || (!low && !high) || (high && high_rate != 44100 && high_rate != 48000)) {
      return false;
   }
   g_mutex_lock(&e->lock);
   oscillator_t *osc = &e->oscillators[slot - 1];
   const rr_audio_osc_config_t cfg = osc->config;
   if (!cfg.active || (low && cfg.frequency_hz >= 16000. * .45) || (high && cfg.frequency_hz >= high_rate * .45)) {
      g_mutex_unlock(&e->lock);
      return false;
   }
   const double phase = osc->phase;
   if (low) {
      osc_render_samples(&cfg, phase, 16000, low, 320);
   }
   if (high) {
      osc_render_samples(&cfg, phase, high_rate, high, high_rate / 50);
   }
   osc->phase = fmod(phase + cfg.frequency_hz * .020, 1.);
   g_mutex_unlock(&e->lock);
   return true;
}
bool rr_audio_engine_osc_render(rr_audio_engine_t *e, unsigned slot, int16_t *iq, size_t frames) {
   return e && rr_audio_engine_osc_render_rate(e, slot, e->sample_rate_hz, iq, frames);
}

bool rr_audio_engine_osc_get(rr_audio_engine_t *e, unsigned slot, rr_audio_osc_config_t *cfg) {
   if (!e || !cfg || slot < 1 || slot > RR_AUDIO_OSC_MAX) {
      return false;
   }
   g_mutex_lock(&e->lock);
   *cfg = e->oscillators[slot - 1].config;
   g_mutex_unlock(&e->lock);
   return true;
}

bool rr_pcm_stream_format_valid(const rr_pcm_stream_format_t *format) {
   return format && format->sample_rate_hz >= 8000 && format->sample_rate_hz <= 192000 && (format->channels == 1 || format->channels == 2) &&
          (format->format == RR_PCM_S16LE || format->format == RR_PCM_F32LE);
}

static float *converter_coefficients(unsigned source_rate, unsigned destination_rate) {
   float *fir = g_new(float, PCM_FIR_PHASES * PCM_FIR_TAPS);
   /* Hann-windowed 32-tap bandlimited converter; for downsampling lower the cutoff before decimation to prevent aliases. The coefficients are calculated
    * ONCE per source, not by the mixer. */
   const double pi = G_PI;
   const double ratio = (double)destination_rate / source_rate;
   const double cutoff = 0.47 * MIN(1., ratio);

   for (unsigned phase = 0; phase < PCM_FIR_PHASES; phase++) {
      double fraction = (double)phase / PCM_FIR_PHASES;
      double total = 0.;

      for (unsigned tap = 0; tap < PCM_FIR_TAPS; tap++) {
         double x = (double)tap - 15. - fraction;
         double window = 0.5 + 0.5 * cos(pi * x / 16.);

         if (fabs(x) > 16.) {
            window = 0.;
         }
         double sinc = fabs(x) < 1e-10 ? 2. * cutoff : sin(2. * pi * cutoff * x) / (pi * x);
         double value = sinc * window;
         fir[phase * PCM_FIR_TAPS + tap] = (float)value;
         total += value;
      }

      if (fabs(total) < 1e-10) {
         total = 1.;
      }

      for (unsigned tap = 0; tap < PCM_FIR_TAPS; tap++) {
         fir[phase * PCM_FIR_TAPS + tap] /= (float)total;
      }
   }
   return fir;
}

bool rr_audio_engine_add_stream_format(rr_audio_engine_t *e, const char *id, const rr_pcm_stream_format_t *format) {
   if (!e || !id || !*id || !rr_pcm_stream_format_valid(format)) {
      return false;
   }
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);
   bool present = s != NULL;

   if (present) {
      if (s->source_format.sample_rate_hz != format->sample_rate_hz || s->source_format.channels != format->channels ||
          s->source_format.format != format->format) {
         g_mutex_unlock(&e->lock);

         return false;
      }
   } else {
      s = g_new0(stream_t, 1);
      s->id = g_strdup(id);
      s->source_format = *format;

      if (format->sample_rate_hz != e->sample_rate_hz) {
         s->fir = converter_coefficients(format->sample_rate_hz, e->sample_rate_hz);
      }
      s->route = 'S';
      s->input_gain[0] = s->input_gain[1] = 1.0;
      s->next = e->streams;
      e->streams = s;
   }
   g_mutex_unlock(&e->lock);

   return true;
}

/* Explicit opt-in for a network RX stream. All values are 20ms blocks.
 * No change to physical/finite sources or PTT-sensitive TX mixers. */
bool rr_audio_engine_jitter_policy(rr_audio_engine_t *e, const char *id,
                                  unsigned min_blocks, unsigned initial_blocks,
                                  unsigned max_blocks) {
   if (!e || !id || min_blocks < 2 || initial_blocks < min_blocks ||
       max_blocks < initial_blocks || max_blocks > 15) {
      return false;
   }
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);
   if (s && (s->jitter_min_blocks != min_blocks ||
             s->jitter_max_blocks != max_blocks || !s->jitter_target_blocks)) {
      s->jitter_min_blocks = min_blocks;
      s->jitter_max_blocks = max_blocks;
      s->jitter_target_blocks = initial_blocks;
      s->jitter_stable_blocks = 0;
   }
   g_mutex_unlock(&e->lock);
   return s != NULL;
}
unsigned rr_audio_engine_jitter_target_ms(rr_audio_engine_t *e, const char *id) {
   if (!e || !id) {
      return 0;
   }
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);
   unsigned target = s ? 20u * (s->jitter_target_blocks ? s->jitter_target_blocks : 4u) : 0;
   g_mutex_unlock(&e->lock);
   return target;
}

bool rr_audio_engine_replace_stream_format(rr_audio_engine_t *e, const char *id,
                                           const rr_pcm_stream_format_t *format) {
   if (!e || !id || !*id || !rr_pcm_stream_format_valid(format))
      return false;
   /* Prepare potentially expensive FIR coefficients before taking the
    * shared producer/mixer lock. No DSP allocation in the tick callback. */
   float *prepared = format->sample_rate_hz != e->sample_rate_hz ?
                     converter_coefficients(format->sample_rate_hz,
                                            e->sample_rate_hz) : NULL;
   if (format->sample_rate_hz != e->sample_rate_hz && !prepared)
      return false;
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);
   if (!s) {
      g_mutex_unlock(&e->lock);
      g_free(prepared);
      return false;
   }
   if (s->source_format.sample_rate_hz == format->sample_rate_hz &&
       s->source_format.channels == format->channels &&
       s->source_format.format == format->format) {
      g_mutex_unlock(&e->lock);
      g_free(prepared);
      return true;
   }
   float *old = s->fir;
   s->fir = prepared;
   s->source_format = *format;
   /* The output queue uses the destination clock, but its old samples
    * came from a different stream epoch. Reset this stream alone while
    * keeping operator-controlled routing and gain settings intact. */
   s->head = s->count = 0;
   s->queue_range_valid = false;
   s->received = 0;
   s->source_position = 0.;
   memset(s->history, 0, sizeof(s->history));
   s->primed = s->ever_primed = s->starved = s->finishing = false;
   s->fade_in = 0;
   s->fanout_capture = NULL;
   s->fanout_count = s->fanout_limit = 0;
   g_mutex_unlock(&e->lock);
   g_free(old);
   return true;
}

bool rr_audio_engine_add_stream(rr_audio_engine_t *e, const char *id) {
   if (!e) {
      return false;
   }
   const rr_pcm_stream_format_t native = {e->sample_rate_hz, 1, RR_PCM_S16LE};

   return rr_audio_engine_add_stream_format(e, id, &native);
}

bool rr_audio_engine_stream_format(rr_audio_engine_t *e, const char *id, rr_pcm_stream_format_t *format) {
   if (!e || !id || !format) {
      return false;
   }
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);

   if (s) {
      *format = s->source_format;
   }
   g_mutex_unlock(&e->lock);

   return s != NULL;
}

bool rr_audio_engine_stream_probe(rr_audio_engine_t *e, const char *id,
                                  bool enabled) {
   if (!e || !id || !*id) {
      return false;
   }
   g_mutex_lock(&e->lock);
   stream_t *stream = find_stream(e, id);
   if (stream) {
      stream->meter_probe = enabled;
      if (!enabled) {
         stream->meter_updated_us = 0;
      }
   }
   g_mutex_unlock(&e->lock);
   return stream != NULL;
}

bool rr_audio_engine_stream_voltage(rr_audio_engine_t *e,
                                    const char *id, unsigned channel,
                                    double *volts) {
   if (!e || !id || !*id || !volts || channel > 1) {
      return false;
   }
   g_mutex_lock(&e->lock);
   stream_t *stream = find_stream(e, id);
   const gint64 at = g_get_monotonic_time();
   const bool valid = stream && stream->meter_updated_us &&
      at >= stream->meter_updated_us &&
      at - stream->meter_updated_us < 500 * 1000;
   if (valid) {
      *volts = CLAMP((double)stream->meter_last[channel] * 10. / 32768.,
                     -10., 10.);
   }
   g_mutex_unlock(&e->lock);
   return valid;
}

bool rr_audio_engine_mixer_observation(rr_audio_engine_t *e, rr_audio_mixer_observation_t *out) {
   if (!e || !out) return false;
   g_mutex_lock(&e->lock);
   *out = (rr_audio_mixer_observation_t){
      .rate_hz=e->sample_rate_hz, .input_frames=e->lifetime_in,
      .output_frames=e->lifetime_out, .dropped_frames=e->lifetime_drops,
      .starvation_events=e->lifetime_starves};
   for (const stream_t *s = e->streams; s; s=s->next) {
      if (s->route=='M' || s->muted) continue;
      out->queue_known = true;
      out->queued_frames = MAX(out->queued_frames, s->count);
      if (s->queue_range_valid) {
         if (!out->queue_range_valid) out->queue_min_frames = s->queue_min_frames;
         else out->queue_min_frames = MIN(out->queue_min_frames, s->queue_min_frames);
         out->queue_max_frames = MAX(out->queue_max_frames, s->queue_max_frames);
         out->queue_range_valid = true;
      }
   }
   g_mutex_unlock(&e->lock);
   return true;
}
bool rr_audio_engine_stream_status(rr_audio_engine_t *e, const char *id, rr_audio_stream_status_t *status) {
   if (!e || !id || !status) {
      return false;
   }
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);

   if (s) {
      *status = (rr_audio_stream_status_t){.source = s->source_format,
                                           .mixer_rate_hz = e->sample_rate_hz,
                                           .queued_frames = s->count,
                                           .queue_min_frames = s->queue_min_frames,
                                           .queue_max_frames = s->queue_max_frames,
                                           .queue_range_valid = s->queue_range_valid,
                                           .dropped_frames = s->dropped_frames,
                                           .starvation_events = s->starvation_events,
                                           .resampling = s->fir != NULL,
                                           .route = s->route, .muted = s->muted};
   }
   g_mutex_unlock(&e->lock);

   return s != NULL;
}


/* Snapshot the actual culprit sources, rather than assuming that every
 * aggregate RX underrun came from the last remote decoder or the speaker.
 * These counters are independent of the ten-second engine stats reset. */
size_t rr_audio_engine_source_health(rr_audio_engine_t *e,
                                     rr_audio_source_health_t *out,
                                     size_t capacity, bool reset) {
   if (!e) return 0;
   if (!out) capacity = 0;
   size_t affected = 0, selected = 0;
   g_mutex_lock(&e->lock);
   for (stream_t *s = e->streams; s; s = s->next) {
      if (s->health_underruns || s->health_rebuffers ||
          s->health_starves || s->health_drops) {
         affected++;
         if (capacity) {
            rr_audio_source_health_t item = {0};
            g_strlcpy(item.source, s->id, sizeof(item.source));
            item.underrun_blocks = s->health_underruns;
            item.rebuffer_blocks = s->health_rebuffers;
            item.starvation_events = s->health_starves;
            item.overflow_frames = s->health_drops;
            item.queued_frames = s->count;
            item.route = s->route;
            if (selected < capacity) {
               out[selected++] = item;
            } else {
               size_t least = 0;
               for (size_t i = 1; i < selected; i++)
                  if (out[i].underrun_blocks + out[i].overflow_frames <
                      out[least].underrun_blocks + out[least].overflow_frames)
                     least = i;
               if (item.underrun_blocks + item.overflow_frames >
                   out[least].underrun_blocks + out[least].overflow_frames)
                  out[least] = item;
            }
         }
      }
      if (reset)
         s->health_underruns = s->health_rebuffers =
            s->health_starves = s->health_drops = 0;
   }
   g_mutex_unlock(&e->lock);
   return affected;
}
/* Move an entire stream set between mixer clock domains under one
 * two-engine critical section. The caller must hold its graph/producer edit
 * gate so a dispatch cannot race an epoch switch. No allocation, DSP
 * construction, or callback is performed while either mixer lock is held. */
bool rr_audio_engine_migrate_streams_formats(rr_audio_engine_t *from, rr_audio_engine_t *to,
                                             const char *const *ids,
                                             const rr_pcm_stream_format_t *formats,
                                             size_t count) {
   /* from == to is a useful atomic batch rate retune: the same mixer can
    * change source-native formats without unlinking/re-registering streams. */
   if (!from || !to || (!formats && from == to) || !ids || !count || count > 1024)
      return false;
   typedef struct {
      rr_pcm_stream_format_t format;
      rr_pcm_stream_format_t original;
      float *fir;
   } staged_t;
   staged_t *staged = g_try_new0(staged_t, count);
   if (!staged) return false;
   bool ok = true;
   /* Probe immutable-by-contract formats, then stage the destination FIR
    * outside the mixer locks. Revalidate all formats before committing. */
   for (size_t i = 0; i < count && ok; i++) {
      if (!ids[i] || !*ids[i]) {
         ok = false;
         break;
      }
      for (size_t j = 0; j < i; j++)
         if (!strcmp(ids[i], ids[j])) {
            ok = false;
            break;
         }
      if (!ok || !rr_audio_engine_stream_format(from, ids[i], &staged[i].original)) {
         ok = false;
         break;
      }
      staged[i].format = formats ? formats[i] : staged[i].original;
      if (!rr_pcm_stream_format_valid(&staged[i].format)) {
         ok = false;
         break;
      }
      if (staged[i].format.sample_rate_hz != to->sample_rate_hz) {
         staged[i].fir = converter_coefficients(staged[i].format.sample_rate_hz,
                                                to->sample_rate_hz);
         if (!staged[i].fir) ok = false;
      }
   }
   if (ok) {
      /* Stable total ordering prevents two simultaneous reverse migrations
       * from deadlocking; callbacks are always invoked after unlock. */
      rr_audio_engine_t *first = (uintptr_t)from < (uintptr_t)to ? from : to;
      rr_audio_engine_t *second = first == from ? to : from;
      g_mutex_lock(&first->lock);
      if (first != second) g_mutex_lock(&second->lock);
      for (size_t i = 0; i < count; i++) {
         stream_t *s = find_stream(from, ids[i]);
         if (!s || (from != to && find_stream(to, ids[i])) ||
             s->source_format.sample_rate_hz != staged[i].original.sample_rate_hz ||
             s->source_format.channels != staged[i].original.channels ||
             s->source_format.format != staged[i].original.format) {
            ok = false;
            break;
         }
      }
      if (ok) {
         for (size_t i = 0; i < count; i++) {
            stream_t *s;
            if (from == to) {
               s = find_stream(from, ids[i]);
            } else {
               stream_t **slot = &from->streams;
               while (*slot && strcmp((*slot)->id, ids[i]))
                  slot = &(*slot)->next;
               s = *slot;
               *slot = s->next;
            }
            float *old_fir = s->fir;
            s->fir = staged[i].fir;
            s->source_format = staged[i].format;
            staged[i].fir = old_fir; /* free old filters after unlock */
            /* The queued audio belongs to the old mixer clock. Never
             * replay it at the new clock or reuse incompatible FIR state. */
            s->head = s->count = 0;
            s->queue_range_valid = false;
            s->received = 0;
            s->source_position = 0.;
            memset(s->history, 0, sizeof(s->history));
            s->primed = s->ever_primed = s->starved = s->finishing = false;
            s->fade_in = 0;
            s->fanout_capture = NULL;
            s->fanout_count = s->fanout_limit = 0;
            if (from != to) {
               s->next = to->streams;
               to->streams = s;
            }
         }
      }
      if (first != second) g_mutex_unlock(&second->lock);
      g_mutex_unlock(&first->lock);
   }
   for (size_t i = 0; i < count; i++) g_free(staged[i].fir);
   g_free(staged);
   return ok;
}

bool rr_audio_engine_migrate_streams(rr_audio_engine_t *from, rr_audio_engine_t *to,
                                     const char *const *ids, size_t count) {
   return rr_audio_engine_migrate_streams_formats(from, to, ids, NULL, count);
}

void rr_audio_engine_remove_stream(rr_audio_engine_t *e, const char *id) {
   if (!e || !id) {
      return;
   }
   g_mutex_lock(&e->lock);
   stream_t **slot = &e->streams;
   while (*slot) {
      if (!strcmp((*slot)->id, id)) {
         stream_t *s = *slot;
         *slot = s->next;
         g_free(s->id);
         g_free(s->fir);
         g_free(s);
         break;
      }
      slot = &(*slot)->next;
   }
   g_mutex_unlock(&e->lock);
}

/* The queue is in the immutable output-clock domain. All work here is performed by the PRODUCER, never inside tick() or the output callback. */
static void enqueue_stereo(rr_audio_engine_t *e, stream_t *s, float l, float r) {
   /* Only explicitly network-buffered streams may queue beyond the
    * ordinary 240ms limit. Keep one spare 20ms block above the highest
    * adaptive prime threshold, so bursts can actually refill it. */
   size_t max = (s->jitter_max_blocks > 12u ? 16u : 12u) *
                e->block_frames;

   if (s->count >= max) {
      s->head = (s->head + 1) % AUDIO_CAPACITY;
      s->count--;
      e->stats.overflow_samples++;
      s->dropped_frames++;
      s->health_drops++;
      e->lifetime_drops++;
   }
   size_t index = (s->head + s->count) % AUDIO_CAPACITY;
   s->samples[2 * index] = (int16_t)CLAMP(l, (float)INT16_MIN, (float)INT16_MAX);
   s->samples[2 * index + 1] = (int16_t)CLAMP(r, (float)INT16_MIN, (float)INT16_MAX);
   if (s->fanout_capture && s->fanout_count < s->fanout_limit) {
      size_t at = 2 * s->fanout_count++;
      s->fanout_capture[at] = s->samples[2 * index];
      s->fanout_capture[at + 1] = s->samples[2 * index + 1];
   }
   s->count++;
   if (s->queue_range_valid && s->count > s->queue_max_frames)
      s->queue_max_frames = s->count;
   e->stats.max_queued_samples = MAX(e->stats.max_queued_samples, s->count);
}

typedef void (*converter_output_fn)(void *user, float l, float r);
/* Shared FIR kernel: worker-local state, output dispatch independent of
 * the mixer. No queue, device, graph or GTK assumptions here. */
static void converter_sample(float *history, uint64_t *received, double *position,
                             const float *fir, double step, double limit,
                             float l, float r, converter_output_fn output, void *user) {
   uint64_t n = (*received)++;
   size_t h = 2 * (n % PCM_HISTORY);
   history[h] = l;
   history[h + 1] = r;
   while (*position + 16. <= (double)n + 1e-9 && *position < limit) {
      uint64_t center = (uint64_t)*position;
      double fraction = *position - (double)center;
      unsigned phase = MIN(PCM_FIR_PHASES - 1, (unsigned)(fraction * PCM_FIR_PHASES + .5));
      const float *weights = fir + phase * PCM_FIR_TAPS;
      double mixed_l = 0., mixed_r = 0.;
      for (unsigned tap = 0; tap < PCM_FIR_TAPS; tap++) {
         int64_t at = (int64_t)center + (int64_t)tap - 15;
         if (at < 0 || (uint64_t)at >= *received) {
            continue;
         }
         size_t pos = 2 * ((uint64_t)at % PCM_HISTORY);
         mixed_l += weights[tap] * history[pos];
         mixed_r += weights[tap] * history[pos + 1];
      }
      output(user, (float)mixed_l, (float)mixed_r);
      *position += step;
   }
}
typedef struct {
   rr_audio_engine_t *engine;
   stream_t *stream;
} converter_mixer_output_t;
static void converter_mixer_enqueue(void *user, float l, float r) {
   converter_mixer_output_t *target = user;
   enqueue_stereo(target->engine, target->stream, l, r);
}
static void converter_feed(rr_audio_engine_t *e, stream_t *s, float l, float r) {
   converter_mixer_output_t target = {e, s};
   converter_sample(s->history, &s->received, &s->source_position, s->fir,
                    (double)s->source_format.sample_rate_hz / e->sample_rate_hz,
                    INFINITY, l, r, converter_mixer_enqueue, &target);
}

struct rr_pcm_resampler {
   unsigned source_rate, destination_rate;
   float *fir;
   pcm_fanout_state_t state;
   bool finished;
};
rr_pcm_resampler_t *rr_pcm_resampler_new(unsigned source_rate, unsigned destination_rate) {
   if (source_rate < 8000 || source_rate > 192000 || destination_rate < 8000 || destination_rate > 192000) {
      return NULL;
   }
   rr_pcm_resampler_t *r = g_new0(rr_pcm_resampler_t, 1);
   r->source_rate = source_rate;
   r->destination_rate = destination_rate;
   if (source_rate != destination_rate) {
      r->fir = converter_coefficients(source_rate, destination_rate);
   }
   return r;
}
void rr_pcm_resampler_free(rr_pcm_resampler_t *r) {
   if (r) {
      g_free(r->fir);
      g_free(r);
   }
}
void rr_pcm_resampler_reset(rr_pcm_resampler_t *r) {
   if (!r)
      return;
   memset(&r->state, 0, sizeof(r->state));
   r->finished = false;
}
size_t rr_pcm_resampler_output_bound(const rr_pcm_resampler_t *r, size_t frames) {
   if (!r || frames > (SIZE_MAX - r->source_rate) / r->destination_rate) {
      return 0;
   }
   if (!r->fir) {
      return frames;
   }
   size_t n = (frames * r->destination_rate + r->source_rate - 1) / r->source_rate;
   return n <= SIZE_MAX - 2 ? n + 2 : 0;
}
typedef struct {
   int16_t *pcm;
   size_t produced;
} converter_buffer_t;
static void converter_buffer_append(void *user, float l, float r) {
   converter_buffer_t *b = user;
   b->pcm[2 * b->produced] = (int16_t)CLAMP(l, (float)INT16_MIN, (float)INT16_MAX);
   b->pcm[2 * b->produced + 1] = (int16_t)CLAMP(r, (float)INT16_MIN, (float)INT16_MAX);
   b->produced++;
}
bool rr_pcm_resampler_process(rr_pcm_resampler_t *r, const int16_t *input, size_t frames,
                              int16_t *output, size_t capacity, size_t *produced) {
   if (produced) {
      *produced = 0;
   }
   size_t bound = rr_pcm_resampler_output_bound(r, frames);
   if (!r || r->finished || !input || !output || !produced || !frames ||
       !bound || capacity < bound || capacity > SIZE_MAX / (2 * sizeof(int16_t)) ||
       frames > SIZE_MAX / (2 * sizeof(int16_t))) {
      return false;
   }
   if (!r->fir) {
      memmove(output, input, frames * 2 * sizeof(int16_t));
      *produced = frames;
      return true;
   }
   if (output == input) {
      return false;
   }
   converter_buffer_t target = {output, 0};
   pcm_fanout_state_t *state = &r->state;
   for (size_t i = 0; i < frames; i++) {
      converter_sample(state->history, &state->received, &state->source_position, r->fir,
                       (double)r->source_rate / r->destination_rate, INFINITY,
                       input[2 * i], input[2 * i + 1], converter_buffer_append, &target);
   }
   *produced = target.produced;
   return true;
}
bool rr_pcm_resampler_finish(rr_pcm_resampler_t *r, int16_t *output, size_t capacity, size_t *produced) {
   if (produced) {
      *produced = 0;
   }
   if (!r || r->finished || !output || !produced ||
       (r->fir && capacity < rr_pcm_resampler_output_bound(r, 17))) {
      return false;
   }
   r->finished = true;
   if (!r->fir) {
      return true;
   }
   converter_buffer_t target = {output, 0};
   pcm_fanout_state_t *state = &r->state;
   double limit = (double)state->received - 1e-9;
   for (unsigned i = 0; i < 17; i++) {
      converter_sample(state->history, &state->received, &state->source_position, r->fir,
                       (double)r->source_rate / r->destination_rate, limit,
                       0.f, 0.f, converter_buffer_append, &target);
   }
   *produced = target.produced;
   return true;
}

static void converter_reset(stream_t *s) {
   memset(s->history, 0, sizeof(s->history));
   s->received = 0;
   s->source_position = 0.;
}

/* All ingress paths enforce the same discontinuity and queue accounting.
 * Called with the destination engine locked. */
static size_t discard_source_burst(rr_audio_engine_t *e, stream_t *s, size_t frames) {
   const size_t limit =
      (s->jitter_max_blocks > 12u ? 16u : 12u) *
      ((size_t)s->source_format.sample_rate_hz / 50u);
   if (frames <= limit) {
      return 0;
   }
   const size_t skipped = frames - limit;
   const uint32_t rate = s->source_format.sample_rate_hz;
   const uint64_t lost = ((uint64_t)skipped / rate) * e->sample_rate_hz +
                         (((uint64_t)skipped % rate) * e->sample_rate_hz) / rate;
   const uint64_t discarded = s->count;
   e->stats.overflow_samples += lost + discarded;
   s->dropped_frames += lost + discarded;
   e->lifetime_drops += lost + discarded;
   s->health_drops += lost + discarded;
   s->head = s->count = 0;
   s->primed = s->ever_primed = s->starved = false;
   s->fade_in = 0;
   converter_reset(s);
   return skipped;
}

static void converter_snapshot(const stream_t *s, pcm_fanout_state_t *state) {
   if (!state) {
      return;
   }
   state->received = s->received;
   state->source_position = s->source_position;
   memcpy(state->history, s->history, sizeof(state->history));
}

static bool converter_matches(const stream_t *s, const pcm_fanout_state_t *state) {
   return s->received == state->received &&
          s->source_position == state->source_position &&
          !memcmp(s->history, state->history, sizeof(state->history));
}

static bool rr_audio_engine_push_pcm_capture(rr_audio_engine_t *e, const char *id,
                                             const void *interleaved, size_t frames,
                                             int16_t *capture, size_t capacity, size_t *captured,
                                             pcm_fanout_state_t *initial, pcm_fanout_state_t *state,
                                             bool native_mono) {
   if (!e || !id || !interleaved || !frames) {
      return false;
   }

   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);

   /* No routed output: intentionally discard producer PCM, not an overrun.
    * Avoid filling a queue that nobody consumes or charging drop counters. */
   if (s && s->route == 'M') {
      if (s->meter_probe && !s->finishing &&
          (s->source_format.channels == 1 ||
           s->source_format.channels == 2)) {
         const size_t channels = s->source_format.channels;
         if (s->source_format.format == RR_PCM_S16LE) {
            const int16_t *samples = interleaved;
            s->meter_last[0] = samples[(frames - 1) * channels];
            s->meter_last[1] = channels == 2 ?
               samples[(frames - 1) * channels + 1] : s->meter_last[0];
            s->meter_updated_us = g_get_monotonic_time();
         } else if (s->source_format.format == RR_PCM_F32LE) {
            const float *samples = interleaved;
            const float l = samples[(frames - 1) * channels];
            const float r = channels == 2 ?
               samples[(frames - 1) * channels + 1] : l;
            s->meter_last[0] = isfinite(l) ?
               CLAMP(l * 32768.f, -32768.f, 32767.f) : 0.f;
            s->meter_last[1] = isfinite(r) ?
               CLAMP(r * 32768.f, -32768.f, 32767.f) : 0.f;
            s->meter_updated_us = g_get_monotonic_time();
         }
      }
      g_mutex_unlock(&e->lock);
      return false;
   }
   if (!s || s->finishing) {
      g_mutex_unlock(&e->lock);

      return false;
   }
   rr_pcm_stream_format_t format = s->source_format;
   if (native_mono && (format.format != RR_PCM_S16LE || format.channels != 1 || s->fir)) {
      g_mutex_unlock(&e->lock);
      return false;
   }
   converter_snapshot(s, initial);
   const size_t stride = (size_t)format.channels * (format.format == RR_PCM_S16LE ? sizeof(int16_t) : sizeof(float));
   if (!stride || frames > SIZE_MAX / stride) {
      g_mutex_unlock(&e->lock);
      return false;
   }
   s->fanout_capture = capture;
   s->fanout_count = 0;
   s->fanout_limit = capacity;
   e->stats.push_calls++;
   e->stats.pushed_samples += frames;
   e->lifetime_in += frames;
   e->stats.max_push_samples = MAX(e->stats.max_push_samples, frames);
   /* Converting minutes of PCM under the mixer lock is wasted work: the
    * output queue only retains 240 ms. Skip the oldest producer frames
    * before FIR processing, just as the legacy native PCM push does. */
   const size_t skipped = discard_source_burst(e, s, frames);
   interleaved = (const guint8 *)interleaved + skipped * stride;
   frames -= skipped;

   for (size_t i = 0; i < frames; i++) {
      float l, r;

      if (format.format == RR_PCM_S16LE) {
         const int16_t *pcm = interleaved;
         l = pcm[i * format.channels];
         r = format.channels == 2 ? pcm[i * 2 + 1] : l;
      } else {
         const float *pcm = interleaved;
         l = CLAMP(isfinite(pcm[i * format.channels]) ? pcm[i * format.channels] * 32768.f : 0.f, -32768.f, 32767.f);
         r = format.channels == 2 ? CLAMP(isfinite(pcm[i * 2 + 1]) ? pcm[i * 2 + 1] * 32768.f : 0.f, -32768.f, 32767.f) : l;
      }

      if (s->fir) {
         converter_feed(e, s, l, r);
      } else {
         enqueue_stereo(e, s, l, r);
      }
      if (i + 1 == frames) {
         s->meter_last[0] = l;
         s->meter_last[1] = r;
         s->meter_updated_us = g_get_monotonic_time();
      }
   }

   if (captured)
      *captured = s->fanout_count;
   converter_snapshot(s, state);
   s->fanout_capture = NULL;
   s->fanout_count = s->fanout_limit = 0;
   g_mutex_unlock(&e->lock);

   return true;
}

bool rr_audio_engine_push_pcm(rr_audio_engine_t *e, const char *id,
                              const void *interleaved, size_t frames) {
   return rr_audio_engine_push_pcm_capture(e, id, interleaved, frames,
                                            NULL, 0, NULL, NULL, NULL, false);
}

/* A single producer batch may have many downstream mixers. Group only
 * matching source formats and output clocks, preserving each consumer's
 * independent queue, route and input trims. Each group uses one FIR.
 * No mixer output callback or GTK code executes under an engine lock.
 * Callers must serialize graph edits with the producer as for push_pcm(). */
size_t rr_audio_engine_push_pcm_fanout(rr_audio_engine_t *const *engines,
                                      size_t count, const char *id,
                                      const void *pcm, size_t frames) {
   if (!engines || !count || !id || !*id || !pcm || !frames) return 0;
   if (count == 1)
      return engines[0] && rr_audio_engine_push_pcm(engines[0], id, pcm, frames) ? 1 : 0;
   size_t delivered = 0;
   bool *handled = g_new0(bool, count);
   /* Allocate conversion capture only if a matching-rate fan-out
    * actually exists; reuse per-thread storage on subsequent chunks. */
   int16_t *converted = NULL;
   pcm_fanout_scratch_t *borrowed = NULL;
   for (size_t i = 0; i < count; i++) {
      if (handled[i] || !engines[i]) continue;
      rr_audio_engine_t *leader = engines[i];
      rr_pcm_stream_format_t input = {0};
      uint32_t clock = rr_audio_engine_sample_rate(leader);
      if (!rr_audio_engine_stream_format(leader, id, &input)) {
         handled[i] = true;
         continue;
      }
      if (input.sample_rate_hz == clock) {
         /* Native clock: there is no FIR to share. */
         handled[i] = true;
         if (rr_audio_engine_push_pcm(leader, id, pcm, frames)) delivered++;
         continue;
      }
      size_t peers = 0;
      for (size_t j = i + 1; j < count; j++) {
         rr_pcm_stream_format_t other = {0};
         if (!handled[j] && engines[j] && engines[j] != leader &&
             rr_audio_engine_sample_rate(engines[j]) == clock &&
             rr_audio_engine_stream_format(engines[j], id, &other) &&
             other.sample_rate_hz == input.sample_rate_hz &&
             other.channels == input.channels && other.format == input.format)
            peers++;
      }
      if (!peers) {
         handled[i] = true;
         if (rr_audio_engine_push_pcm(leader, id, pcm, frames)) delivered++;
         continue;
      }
      /* Only use a routed live stream as leader; mute routes do not
       * advance FIR history. On failure, other members fall back to
       * their own converter so no subscription loses frames. */
      if (!converted) {
         pcm_fanout_scratch_t *scratch = g_private_get(&pcm_fanout_tls);
         if (!scratch) {
            scratch = g_new0(pcm_fanout_scratch_t, 1);
            g_private_set(&pcm_fanout_tls, scratch);
         }
         if (!scratch->busy) {
            borrowed = scratch;
            borrowed->busy = true;
            converted = borrowed->pcm;
         } else {
            /* Re-entrant source dispatch on the same producer thread. */
            converted = g_new(int16_t, AUDIO_CAPACITY * 2);
         }
      }
      /* Capture and conversion are atomic with respect to other
       * producer calls on this stream. No transient capture pointer
       * escapes the engine mutex. */
      size_t produced = 0;
      pcm_fanout_state_t initial = {0}, state = {0};
      bool ok = rr_audio_engine_push_pcm_capture(
         leader, id, pcm, frames, converted, AUDIO_CAPACITY, &produced, &initial, &state, false);
      handled[i] = true;
      if (!ok) continue;
      delivered++;
      size_t reused = 0;
      for (size_t j = i + 1; j < count; j++) {
         if (handled[j] || !engines[j] || engines[j] == leader ||
             rr_audio_engine_sample_rate(engines[j]) != clock) continue;
         rr_pcm_stream_format_t other = {0};
         if (!rr_audio_engine_stream_format(engines[j], id, &other) ||
             other.sample_rate_hz != input.sample_rate_hz ||
             other.channels != input.channels || other.format != input.format)
            continue;
         rr_audio_engine_t *target = engines[j];
         g_mutex_lock(&target->lock);
         stream_t *dest = find_stream(target, id);
         const bool discontinuity = frames > 12u * ((size_t)input.sample_rate_hz / 50u);
         /* Matching clocks alone do not imply matching histories. A new
          * subscriber or one that missed a chunk must convert independently
          * unless this burst deliberately resets both converters. */
         if (dest && dest->route != 'M' && !dest->finishing &&
             (discontinuity || converter_matches(dest, &initial))) {
            (void)discard_source_burst(target, dest, frames);
            /* Mirror the FIR's phase/history but not its expensive
             * convolution. All destination clocks and input formats in
             * this group are identical. */
            dest->received = state.received;
            dest->source_position = state.source_position;
            memcpy(dest->history, state.history, sizeof(dest->history));
            for (size_t k = 0; k < produced; k++)
               enqueue_stereo(target, dest, converted[2*k], converted[2*k+1]);
            target->stats.push_calls++;
            target->stats.pushed_samples += frames;
            target->lifetime_in += frames;
            target->stats.max_push_samples = MAX(target->stats.max_push_samples, frames);
            target->stats.shared_fir_reuses++;
            reused++;
            delivered++;
            handled[j] = true;
         }
         g_mutex_unlock(&target->lock);
      }
      if (reused) {
         g_mutex_lock(&leader->lock);
         leader->stats.shared_fir_batches++;
         g_mutex_unlock(&leader->lock);
      }
   }
   if (borrowed)
      borrowed->busy = false;
   else
      g_free(converted);
   g_free(handled);
   return delivered;
}

bool rr_audio_engine_push(rr_audio_engine_t *e, const char *id, const int16_t *pcm, size_t count) {
   return rr_audio_engine_push_pcm_capture(e, id, pcm, count,
                                          NULL, 0, NULL, NULL, NULL, true);
}

bool rr_audio_engine_stream_mute(rr_audio_engine_t *e, const char *id, bool muted) {
   if (!e || !id || !*id) return false;
   g_mutex_lock(&e->lock);
   stream_t *stream = NULL;
   for (stream_t *s = e->streams; s; s = s->next) {
      if (!strcmp(s->id, id)) {
         stream = s;
         break;
      }
   }
   if (stream && stream->muted != muted) {
      stream->muted = muted;
      /* Do not hold old speech during a gated interval. */
      stream->head = stream->count = 0;
      stream->queue_range_valid = false;
      stream->primed = stream->ever_primed = stream->starved = false;
      stream->fade_in = 0;
   }
   g_mutex_unlock(&e->lock);
   return stream != NULL;
}
bool rr_audio_engine_route(rr_audio_engine_t *e, const char *id, char route) {
   if (!e || !id || (!route || !strchr("LRSM", route))) {
      return false;
   }
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);

   /* Routing a stream to the same destination is a no-op. Previously
    * it flushed live PCM/FIR state and sounded like a reconnect whenever
    * an unrelated graph edit redundantly reapplied the saved route. */
   if (s && s->route != route) {
      s->route = route;
      s->count = s->head = 0;
      s->queue_range_valid = false;
      s->primed = s->ever_primed = s->starved = false;
      s->fade_in = 0;
      converter_reset(s);
   }
   g_mutex_unlock(&e->lock);

   return s != NULL;
}

void rr_audio_engine_stats(rr_audio_engine_t *e, rr_audio_engine_stats_t *out, bool reset) {
   if (!e || !out) {
      return;
   }
   g_mutex_lock(&e->lock);
   *out = e->stats;

   if (reset) {
      memset(&e->stats, 0, sizeof(e->stats));
   }
   g_mutex_unlock(&e->lock);
}

void rr_audio_engine_finish_stream(rr_audio_engine_t *e, const char *id) {
   if (!e || !id) {
      return;
   }
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);

   if (s && !s->finishing) {
      /* Drain the FIR's 16-frame lookahead with silence. Preserve finite playback's actual tail instead of losing the final millisecond. */
      if (s->fir && s->received && s->route != 'M') {
         for (unsigned i = 0; i < 16; i++) {
            converter_feed(e, s, 0.f, 0.f);
         }
      }
      s->finishing = true;
   }
   g_mutex_unlock(&e->lock);
}

size_t rr_audio_engine_pending(rr_audio_engine_t *e, const char *id) {
   if (!e || !id) {
      return 0;
   }
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);
   size_t queued = s ? s->count : 0;
   g_mutex_unlock(&e->lock);

   return queued;
}

bool rr_audio_engine_input_gain(rr_audio_engine_t *e, const char *id, unsigned channel, double db) {
   if (!e || !id || channel >= 2 || !isfinite(db) || db < -60 || db > 12) {
      return false;
   }
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);

   if (s) {
      s->input_db[channel] = db;
      s->input_gain[channel] = pow(10.0, db / 20.0);
   }
   g_mutex_unlock(&e->lock);

   return s != NULL;
}

double rr_audio_engine_input_gain_get(rr_audio_engine_t *e, const char *id, unsigned channel) {
   if (!e || !id || channel >= 2) {
      return 0.0;
   }
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);
   double db = s ? s->input_db[channel] : 0.0;
   g_mutex_unlock(&e->lock);

   return db;
}

bool rr_audio_engine_route_preserve(rr_audio_engine_t *e, const char *id, char route) {
   if (!e || !id || (!route || !strchr("LRSM", route))) {
      return false;
   }
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);

   if (s) {
      s->route = route;
   }
   g_mutex_unlock(&e->lock);

   return s != NULL;
}

bool rr_audio_engine_reset_stream(rr_audio_engine_t *e, const char *id) {
   if (!e || !id) {
      return false;
   }
   g_mutex_lock(&e->lock);
   stream_t *s = find_stream(e, id);

   if (s) {
      s->finishing = s->primed = s->ever_primed = s->starved = false;
      s->head = s->count = s->fade_in = 0;
      s->queue_range_valid = false;
      converter_reset(s);
   }
   g_mutex_unlock(&e->lock);

   return s != NULL;
}

void rr_audio_engine_reset_all(rr_audio_engine_t *e) {
   if (!e)
      return;
   g_mutex_lock(&e->lock);
   for (stream_t *s = e->streams; s; s = s->next) {
      s->finishing = s->primed = s->ever_primed = s->starved = false;
      s->head = s->count = s->fade_in = 0;
      s->queue_range_valid = false;
      converter_reset(s);
   }
   g_mutex_unlock(&e->lock);
}

void rr_audio_engine_gains(rr_audio_engine_t *e, int left_percent, int right_percent) {
   if (!e) {
      return;
   }
   g_mutex_lock(&e->lock);
   e->gain[0] = CLAMP(left_percent, 0, 200);
   e->gain[1] = CLAMP(right_percent, 0, 200);
   g_mutex_unlock(&e->lock);
}
void rr_audio_engine_gain(rr_audio_engine_t *e, unsigned channel, int percent) {
   if (!e || channel > 1) {
      return;
   }
   g_mutex_lock(&e->lock);
   /* Server route gains allow 0..200%; retain the same range in the shared mixer. */
   e->gain[channel] = CLAMP(percent, 0, 200);
   g_mutex_unlock(&e->lock);
}

bool rr_audio_engine_port_gain(rr_audio_engine_t *e, bool sink_input, unsigned channel, double db) {
   if (!e || channel > 1 || !isfinite(db) || db < -60 || db > 12) {
      return false;
   }
   g_mutex_lock(&e->lock);
   double *values = sink_input ? e->sink_gain : e->mix_gain;
   double *decibels = sink_input ? e->sink_db : e->mix_db;
   decibels[channel] = db;
   values[channel] = pow(10.0, db / 20.0);
   g_mutex_unlock(&e->lock);

   return true;
}

double rr_audio_engine_port_gain_get(rr_audio_engine_t *e, bool sink_input, unsigned channel) {
   if (!e || channel > 1) {
      return 0.;
   }
   g_mutex_lock(&e->lock);
   double db = (sink_input ? e->sink_db : e->mix_db)[channel];
   g_mutex_unlock(&e->lock);

   return db;
}
