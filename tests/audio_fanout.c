// SPDX-License-Identifier: GPL-2.0-only
/* Headless producer fan-out test: no GTK, hardware or server required. */
#include <librustyrig/audio.engine.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <string.h>

typedef struct {
   volatile gint mask;
   volatile gint callbacks;
} channel_sink_t;
static void observe_channels(const int16_t *pcm, size_t frames,
                             unsigned mask, void *user) {
   channel_sink_t *sink = user;
   assert(pcm && frames == 320);
   g_atomic_int_set(&sink->mask, (gint)mask);
   g_atomic_int_inc(&sink->callbacks);
}
static void wait_for_channels(channel_sink_t *sink, unsigned mask) {
   for (unsigned attempts = 0; attempts < 75; attempts++) {
      if ((unsigned)g_atomic_int_get(&sink->mask) == mask)
         return;
      g_usleep(20000);
   }
   assert((unsigned)g_atomic_int_get(&sink->mask) == mask);
}
static rr_audio_engine_t *make_sink(unsigned output_rate) {
   rr_audio_engine_t *engine = rr_audio_engine_new_rate(output_rate, NULL, NULL);
   assert(engine);
   const rr_pcm_stream_format_t source = {16000, 1, RR_PCM_S16LE};
   assert(rr_audio_engine_add_stream_format(engine, "test.source", &source));
   assert(rr_audio_engine_route(engine, "test.source", 'S'));
   return engine;
}

int main(void) {
   rr_audio_engine_t *a = make_sink(48000);
   rr_audio_engine_t *b = make_sink(48000);
   rr_audio_engine_t *c = make_sink(44100);
   rr_audio_engine_t *targets[] = {a, b, c};
   int16_t block[320];
   for (unsigned i = 0; i < 320; i++)
      block[i] = (int16_t)(8000 * sin(2. * 3.141592653589793 * i / 37.));
   assert(rr_audio_engine_input_gain(a, "test.source", 0, -6.));
   assert(rr_audio_engine_input_gain(b, "test.source", 0, 3.));
   assert(fabs(rr_audio_engine_input_gain_get(a, "test.source", 0) -
               rr_audio_engine_input_gain_get(b, "test.source", 0)) > 5.);
   for (unsigned iteration = 0; iteration < 5; iteration++)
      assert(rr_audio_engine_push_pcm_fanout(targets, 3, "test.source", block, 320) == 3);
   size_t ap = rr_audio_engine_pending(a, "test.source");
   size_t bp = rr_audio_engine_pending(b, "test.source");
   size_t cp = rr_audio_engine_pending(c, "test.source");
   assert(ap > 0 && ap == bp && cp > 0);
   rr_audio_stream_status_t as = {0}, bs = {0};
   assert(rr_audio_engine_stream_status(a, "test.source", &as));
   assert(rr_audio_engine_stream_status(b, "test.source", &bs));
   assert(as.resampling && bs.resampling);
   assert(as.mixer_rate_hz == 48000 && bs.mixer_rate_hz == 48000);
   rr_audio_engine_stats_t a_stats = {0}, b_stats = {0}, c_stats = {0};
   rr_audio_engine_stats(a, &a_stats, false);
   rr_audio_engine_stats(b, &b_stats, false);
   rr_audio_engine_stats(c, &c_stats, false);
   /* Five source pushes need five FIR conversions for the two 48k
    * consumers, rather than ten. The 44.1k consumer has its own clock. */
   assert(a_stats.shared_fir_batches == 5);
   assert(b_stats.shared_fir_reuses == 5);
   assert(c_stats.shared_fir_reuses == 0);
   /* A burst beyond the 240ms queue ceiling resets every subscriber,
    * not just the FIR leader, and still performs only one 48k conversion. */
   int16_t burst[6000];
   for (size_t i = 0; i < 6000; i++)
      burst[i] = (int16_t)(4000 * sin(2. * 3.141592653589793 * i / 61.));
   assert(rr_audio_engine_push_pcm_fanout(targets, 3, "test.source", burst, 6000) == 3);
   assert(rr_audio_engine_pending(a, "test.source") ==
          rr_audio_engine_pending(b, "test.source"));
   rr_audio_engine_stats(a, &a_stats, false);
   rr_audio_engine_stats(b, &b_stats, false);
   assert(a_stats.shared_fir_batches == 6 && b_stats.shared_fir_reuses == 6);
   /* Removing one consumer must not delete or change the other. */
   rr_audio_engine_remove_stream(a, "test.source");
   rr_audio_engine_t *remaining[] = {b, c};
   assert(rr_audio_engine_push_pcm_fanout(remaining, 2, "test.source", block, 320) == 2);
   assert(rr_audio_engine_pending(b, "test.source") > bp);
   assert(rr_audio_engine_pending(c, "test.source") > cp);
   /* A newly joined sink has not received the leader's FIR history.
    * It must behave exactly like an independent converter until a shared
    * discontinuity resets their histories. */
   rr_audio_engine_t *late = make_sink(48000);
   rr_audio_engine_t *reference = make_sink(48000);
   rr_audio_engine_t *late_targets[] = {b, late};
   assert(rr_audio_engine_push_pcm_fanout(late_targets, 2, "test.source", block, 320) == 2);
   assert(rr_audio_engine_push_pcm(reference, "test.source", block, 320));
   assert(rr_audio_engine_pending(late, "test.source") ==
          rr_audio_engine_pending(reference, "test.source"));
   rr_audio_engine_stats(late, &b_stats, false);
   assert(b_stats.shared_fir_reuses == 0);
   rr_audio_engine_free(late);
   rr_audio_engine_free(reference);

   /* All subscribers carry real FIR history, even followers. EOF must
    * flush the same lookahead on each independent queue. */
   rr_audio_engine_t *eof_a = make_sink(48000);
   rr_audio_engine_t *eof_b = make_sink(48000);
   rr_audio_engine_t *eof_targets[] = {eof_a, eof_b};
   assert(rr_audio_engine_push_pcm_fanout(eof_targets, 2, "test.source", block, 320) == 2);
   const size_t before_eof = rr_audio_engine_pending(eof_a, "test.source");
   assert(before_eof == rr_audio_engine_pending(eof_b, "test.source"));
   rr_audio_engine_finish_stream(eof_a, "test.source");
   rr_audio_engine_finish_stream(eof_b, "test.source");
   assert(rr_audio_engine_pending(eof_a, "test.source") > before_eof);
   assert(rr_audio_engine_pending(eof_a, "test.source") ==
          rr_audio_engine_pending(eof_b, "test.source"));
   rr_audio_engine_free(eof_a);
   rr_audio_engine_free(eof_b);
   rr_audio_engine_free(a);
   rr_audio_engine_free(b);
   rr_audio_engine_free(c);

   /* A producer changing clock in the same output bus must not tear down
    * its mixer, lose operator route/gain, or replay stale queued samples. */
   rr_audio_engine_t *retune = make_sink(48000);
   assert(rr_audio_engine_input_gain(retune, "test.source", 0, -9.));
   assert(rr_audio_engine_push_pcm(retune, "test.source", block, 320));
   assert(rr_audio_engine_pending(retune, "test.source") > 0);
   const rr_pcm_stream_format_t changed = {44100, 1, RR_PCM_S16LE};
   assert(rr_audio_engine_replace_stream_format(retune, "test.source", &changed));
   rr_audio_stream_status_t switched = {0};
   assert(rr_audio_engine_stream_status(retune, "test.source", &switched));
   assert(switched.source.sample_rate_hz == 44100 &&
          switched.mixer_rate_hz == 48000 && switched.resampling);
   assert(switched.route == 'S');
   assert(fabs(rr_audio_engine_input_gain_get(retune, "test.source", 0) + 9.) < 0.001);
   assert(rr_audio_engine_pending(retune, "test.source") == 0);
   int16_t high[882] = {0};
   assert(rr_audio_engine_push_pcm(retune, "test.source", high, 882));
   assert(rr_audio_engine_pending(retune, "test.source") > 0);
   const rr_pcm_stream_format_t native = {48000, 1, RR_PCM_S16LE};
   assert(rr_audio_engine_replace_stream_format(retune, "test.source", &native));
   assert(rr_audio_engine_stream_status(retune, "test.source", &switched));
   assert(!switched.resampling && switched.source.sample_rate_hz == 48000);
   assert(rr_audio_engine_pending(retune, "test.source") == 0);
   assert(!rr_audio_engine_replace_stream_format(retune, "missing", &changed));
   assert(rr_audio_engine_stream_status(retune, "test.source", &switched));
   assert(switched.source.sample_rate_hz == 48000);
   rr_audio_engine_free(retune);
   /* Exercise the same lock protocol with the 20 ms playback scheduler
    * running concurrently. No DSP state may be freed under its tick. */
   rr_audio_engine_t *running = make_sink(48000);
   assert(rr_audio_engine_start(running));
   int16_t sample48[960] = {0};
   for (unsigned i = 0; i < 24; i++) {
      const rr_pcm_stream_format_t fmt = {
         i & 1 ? 48000u : 44100u, 1, RR_PCM_S16LE
      };
      assert(rr_audio_engine_replace_stream_format(running, "test.source", &fmt));
      assert(rr_audio_engine_push_pcm(running, "test.source", sample48,
                                      fmt.sample_rate_hz / 50));
      rr_audio_stream_status_t status = {0};
      assert(rr_audio_engine_stream_status(running, "test.source", &status));
      assert(status.source.sample_rate_hz == fmt.sample_rate_hz);
   }
   rr_audio_engine_stop(running);
   rr_audio_engine_free(running);
   /* A stereo effect exposes two mono graph streams. Their PCM clocks
    * must be published together even when both remain in the HQ mixer. */
   rr_audio_engine_t *stereo_effect = rr_audio_engine_new_rate(48000, NULL, NULL);
   assert(stereo_effect);
   const rr_pcm_stream_format_t native16 = {16000, 1, RR_PCM_S16LE};
   assert(rr_audio_engine_add_stream_format(stereo_effect, "effect.left", &native16));
   assert(rr_audio_engine_add_stream_format(stereo_effect, "effect.right", &native16));
   const char *effect_ids[] = {"effect.left", "effect.right"};
   const char *duplicate_ids[] = {"effect.left", "effect.left"};
   const rr_pcm_stream_format_t high_rate[] = {
      {44100, 1, RR_PCM_S16LE}, {44100, 1, RR_PCM_S16LE}
   };
   const rr_pcm_stream_format_t invalid_rate[] = {
      {48000, 1, RR_PCM_S16LE}, {0, 1, RR_PCM_S16LE}
   };
   assert(!rr_audio_engine_migrate_streams_formats(stereo_effect, stereo_effect,
                                                   duplicate_ids, high_rate, 2));
   assert(!rr_audio_engine_migrate_streams_formats(stereo_effect, stereo_effect,
                                                   effect_ids, invalid_rate, 2));
   rr_audio_stream_status_t left_state = {0}, right_state = {0};
   assert(rr_audio_engine_stream_status(stereo_effect, effect_ids[0], &left_state));
   assert(rr_audio_engine_stream_status(stereo_effect, effect_ids[1], &right_state));
   assert(left_state.source.sample_rate_hz == 16000);
   assert(right_state.source.sample_rate_hz == 16000);
   assert(rr_audio_engine_migrate_streams_formats(stereo_effect, stereo_effect,
                                                  effect_ids, high_rate, 2));
   assert(rr_audio_engine_stream_status(stereo_effect, effect_ids[0], &left_state));
   assert(rr_audio_engine_stream_status(stereo_effect, effect_ids[1], &right_state));
   assert(left_state.source.sample_rate_hz == 44100 && left_state.resampling);
   assert(right_state.source.sample_rate_hz == 44100 && right_state.resampling);
   rr_audio_engine_free(stereo_effect);
   /* Codec boundaries receive actual contributing lane topology, not a
    * signal-amplitude guess. Routing a mono producer to only R must never
    * be mistaken for silence on L. */
   {
      channel_sink_t sink = {0};
      rr_audio_engine_t *transport = rr_audio_engine_new_rate_channels(
         16000, observe_channels, &sink);
      assert(transport);
      assert(rr_audio_engine_add_stream_format(transport, "tx", &native16));
      assert(rr_audio_engine_route(transport, "tx", 'L'));
      assert(rr_audio_engine_start(transport));
      for (unsigned i = 0; i < 5; i++)
         assert(rr_audio_engine_push_pcm(transport, "tx", block, 320));
      wait_for_channels(&sink, 1);
      assert(rr_audio_engine_route(transport, "tx", 'R'));
      g_atomic_int_set(&sink.mask, 0);
      for (unsigned i = 0; i < 5; i++)
         assert(rr_audio_engine_push_pcm(transport, "tx", block, 320));
      wait_for_channels(&sink, 2);
      assert(rr_audio_engine_route(transport, "tx", 'S'));
      g_atomic_int_set(&sink.mask, 0);
      for (unsigned i = 0; i < 5; i++)
         assert(rr_audio_engine_push_pcm(transport, "tx", block, 320));
      wait_for_channels(&sink, 3);
      rr_audio_engine_stop(transport);
      rr_audio_engine_free(transport);
   }
   /* Transport framing selects physical lanes, not a stereo average. */
   {
      const int16_t stereo[] = {1000, -3000, 2000, -4000};
      int16_t packed[4] = {0};
      assert(rr_pcm_pack_transport_s16(packed, stereo, 2, 1));
      assert(packed[0] == 1000 && packed[1] == 2000);
      assert(rr_pcm_pack_transport_s16(packed, stereo, 2, 2));
      assert(packed[0] == -3000 && packed[1] == -4000);
      assert(rr_pcm_pack_transport_s16(packed, stereo, 2, 3));
      assert(memcmp(packed, stereo, sizeof(stereo)) == 0);
      assert(!rr_pcm_pack_transport_s16(packed, stereo, 2, 0));
      assert(!rr_pcm_pack_transport_s16(packed, stereo, 2, 4));
   }
   puts("PCM shared FIR fan-out, atomic stereo retune and live rate replacement: PASS");
   return 0;
}
