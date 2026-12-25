// SPDX-License-Identifier: GPL-2.0-only
/* RustyRig client audio clock and PCM engine. No GTK or GStreamer dependencies. The output callback runs on the audio thread and must not access GTK or
 * unsynchronized fwdsp registry state. */
#ifndef LIBRUSTYRIG_AUDIO_ENGINE_H
#define LIBRUSTYRIG_AUDIO_ENGINE_H
#include <glib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
/* Explicit PCM format contract for future negotiated source rates. Validation accepts common rates; an individual mixer must still resample upstream or reject
 * a format it cannot consume without misclocking. */
typedef enum { RR_PCM_S16LE = 1, RR_PCM_F32LE = 2 } rr_pcm_sample_format_t;
typedef struct {
   uint32_t sample_rate_hz;
   uint8_t channels;
   rr_pcm_sample_format_t format;
} rr_pcm_stream_format_t;
bool rr_pcm_stream_format_valid(const rr_pcm_stream_format_t *format);
typedef struct rr_audio_engine rr_audio_engine_t;
/* Worker-owned synchronous stereo S16 converter. Uses the same bandlimited
 * FIR as the mixer, without a playback thread or an audio queue.
 * Output is interleaved stereo. The caller provides enough capacity using
 * output_bound; finish drains the finite stream's filter lookahead. */
typedef struct rr_pcm_resampler rr_pcm_resampler_t;
rr_pcm_resampler_t *rr_pcm_resampler_new(unsigned source_rate, unsigned destination_rate);
void rr_pcm_resampler_free(rr_pcm_resampler_t *resampler);
/* Forget in-flight filter samples on a disconnected PCM cable. The caller
 * must serialize with rr_pcm_resampler_process on this same instance. */
void rr_pcm_resampler_reset(rr_pcm_resampler_t *resampler);
size_t rr_pcm_resampler_output_bound(const rr_pcm_resampler_t *resampler, size_t source_frames);
bool rr_pcm_resampler_process(rr_pcm_resampler_t *resampler, const int16_t *input, size_t frames,
                              int16_t *output, size_t capacity, size_t *produced);
bool rr_pcm_resampler_finish(rr_pcm_resampler_t *resampler, int16_t *output, size_t capacity, size_t *produced);
/* Native pull-based I/Q oscillator, not implicitly connected to a sink.
 * I=sin(phase), Q=cos(phase), sharing a continuous phase accumulator.
 * Waveform: 0 sine, 1 square, 2 triangle, 3 saw.
 */
#define RR_AUDIO_OSC_MAX 8u
typedef struct {
   bool active;
   double frequency_hz;
   double level_db;
   unsigned waveform;
   char route; /* reserved for future patch profiles; M=unconnected */
} rr_audio_osc_config_t;
bool rr_audio_engine_osc_set(rr_audio_engine_t *engine, unsigned slot, const rr_audio_osc_config_t *config);
bool rr_audio_engine_osc_get(rr_audio_engine_t *engine, unsigned slot, rr_audio_osc_config_t *config);
/* The downstream consumer chooses the clock: 16/44.1/48 kHz.
 * Calling with a rate incompatible with the configured frequency fails
 * without advancing the oscillator's phase. One graph scheduler must render
 * once per time interval, then fan out the samples to multiple destinations.
 * Caller supplies frames*2 S16 output samples; no implicit routing.
 */
bool rr_audio_engine_osc_render_rate(rr_audio_engine_t *engine, unsigned slot, uint32_t sample_rate_hz, int16_t *iq, size_t frames);
/* Render the same 20 ms instant at low and/or HQ clocks, advancing phase
 * only once even when both consumers are attached.  Pass NULL to omit a bus.
 * Caller supplies 320*2 low samples and (hq_rate/50)*2 high samples. */
bool rr_audio_engine_osc_render_dual(rr_audio_engine_t *engine, unsigned slot, int16_t *low_iq, int16_t *hq_iq, uint32_t hq_rate_hz);
/* Compatibility: render at the engine's own clock. */
bool rr_audio_engine_osc_render(rr_audio_engine_t *engine, unsigned slot, int16_t *iq, size_t frames);

/* Physical speaker fanout at the native HQ device clock. Each edge picks
 * one channel of an existing PCM source and one physical sink channel. The
 * operation never resamples or mutates its sources. Stereo sources may fan
 * out into any independent 4/6/8-channel sink (FL/FR/FC/LFE/RL/RR/SL/SR
 * in GStreamer canonical channel order). The caller owns its clock and
 * provides fully populated, same-rate frames from the graph scheduler. */
#define RR_AUDIO_MAX_DEVICE_CHANNELS 8u
/* A wire is ONE channel, independent of hardware buffer layout.
 * An interleaved source is exposed by a strided view; no deinterleaving
 * allocation or copy occurs until a DSP consumer explicitly requires it.
 * Planar sources use stride=1. The owner keeps the samples alive for
 * the duration of the synchronous graph dispatch. */
typedef struct {
   const int16_t *samples;
   size_t stride;  /* S16 elements between successive frames; >=1 */
} rr_pcm_channel_view_s16_t;
typedef struct {
   const int16_t *samples;
   size_t stride;
   unsigned sink_channel;
   unsigned gain_percent; /* 0..200; fan-in is explicit mixer behavior */
} rr_pcm_channel_mix_edge_s16_t;
bool rr_pcm_channel_view_interleaved_s16(rr_pcm_channel_view_s16_t *out,
                                          const int16_t *interleaved,
                                          unsigned channels, unsigned channel);
bool rr_pcm_channel_copy_s16(int16_t *output, const rr_pcm_channel_view_s16_t *source,
                             size_t frames);
/* Mix individual channel wires into N independent physical output lanes.
 * Exactly one DSP mixer operation performs fan-in; this is not an automatic
 * translation at a sound-card port. No heap allocation in the audio path. */
bool rr_pcm_channels_mix_views_s16(int16_t *output, size_t frames,
                                    unsigned output_channels,
                                    const rr_pcm_channel_mix_edge_s16_t *edges,
                                    size_t edge_count);
typedef struct {
   const int16_t *pcm;       /* Interleaved source, frames * source_channels */
   unsigned source_channels; /* 1..RR_AUDIO_MAX_DEVICE_CHANNELS */
   unsigned source_channel;  /* 0-based index in source */
   unsigned sink_channel;    /* 0-based physical output channel */
   unsigned gain_percent;    /* 0..200, per edge */
} rr_audio_channel_edge_t;
/* Validates all edges before touching destination. Sums with saturation,
 * including multiple sources into one sink channel, and silences unconnected
 * channels. The output must not alias any source. Returns false on bad topology. */
bool rr_audio_channels_mix_s16(int16_t *output, size_t frames, unsigned sink_channels, const rr_audio_channel_edge_t *edges, size_t edge_count);
/* Legacy codec/mixer adapter: explicitly duplicate one stereo capture lane
 * to two channels. New graph edges should use channel views above instead.
 * Returns false without changing output for invalid input. */
bool rr_audio_channels_capture_lane_s16(int16_t *output, const int16_t *stereo, size_t frames, unsigned channel);
/* Pack only the explicitly wired L/R lanes at a transport boundary.
 * mask: 1=L (mono), 2=R (mono), 3=L+R (interleaved stereo).
 * No downmix, duplication, silence detection or hidden gain adjustment.
 * Caller allocates frames * popcount(mask) output samples. */
bool rr_pcm_pack_transport_s16(int16_t *output, const int16_t *stereo,
                               size_t frames, unsigned mask);
typedef void (*rr_audio_output_fn)(const int16_t *stereo, size_t frames, void *user);
/* Channel-aware mixer output. A mask bit is set only for a lane that had
 * actual routed PCM during this tick, independent of sample amplitude.
 * A transport may encode mono from either lane or negotiate two channels.
 * Interleaving remains an implementation detail of this callback. */
typedef void (*rr_audio_output_channels_fn)(const int16_t *interleaved,
                                             size_t frames, unsigned mask,
                                             void *user);
typedef struct {
   uint64_t blocks, late_ticks, max_late_us, skipped_blocks;
   uint64_t underrun_blocks, overflow_samples;
   uint64_t startup_blocks, rebuffer_blocks, starvation_events;
   uint64_t push_calls, pushed_samples, max_push_samples, max_queued_samples;
   uint64_t shared_fir_batches, shared_fir_reuses; /* Producer-side conversion reuse, never mixer-thread DSP. */
} rr_audio_engine_stats_t;
/* Native 16 kHz compatibility constructor; optional 44.1/48 kHz mix clock. */
rr_audio_engine_t *rr_audio_engine_new(rr_audio_output_fn output, void *user);
rr_audio_engine_t *rr_audio_engine_new_rate(uint32_t sample_rate_hz, rr_audio_output_fn output, void *user);
/* Variant for physical/network boundaries that require explicit L/R status.
 * Does not insert stereo processing into any other graph node. */
rr_audio_engine_t *rr_audio_engine_new_rate_channels(uint32_t sample_rate_hz,
                                                    rr_audio_output_channels_fn output,
                                                    void *user);
uint32_t rr_audio_engine_sample_rate(const rr_audio_engine_t *engine);

/* Independent pre-gain tap; receives routed/mixed PCM before L/R listening gain. */
/* Default: idle mixers do not call their sink (important for fwdsp codecs).
 * Enable only for continuous-clock playback devices that need zero PCM
 * during silence. Does not change the pre-gain analysis tap. */
void rr_audio_engine_set_idle_output(rr_audio_engine_t *engine, bool enabled);
void rr_audio_engine_set_pre_gain_tap(rr_audio_engine_t *engine, rr_audio_output_fn tap, void *user);
bool rr_audio_engine_start(rr_audio_engine_t *engine);
void rr_audio_engine_stop(rr_audio_engine_t *engine);
/* Control-owner operations, serialized with start/stop/free. Suspend rejects
 * new PCM and waits for the current mix/tap/output callback to finish, then
 * discards queued audio and SRC history. It does not remove streams or their
 * routing. Never call suspend from a mixer callback or hold a lock required
 * by one. Resume keeps the original device clock and starts a fresh queue. */
bool rr_audio_engine_suspend(rr_audio_engine_t *engine);
void rr_audio_engine_resume(rr_audio_engine_t *engine);
bool rr_audio_engine_suspended(rr_audio_engine_t *engine);
void rr_audio_engine_free(rr_audio_engine_t *engine);
bool rr_audio_engine_add_stream(rr_audio_engine_t *engine, const char *id);
/* Register source PCM rate, format and mono/stereo layout. A bounded producer-side resampler converts input into the engine clock; the audio mixer thread
 * performs no sample-rate conversion. */
bool rr_audio_engine_add_stream_format(rr_audio_engine_t *engine, const char *id, const rr_pcm_stream_format_t *format);
/* Network RX opt-in, thresholds in 20 ms blocks (2..10). */
bool rr_audio_engine_jitter_policy(rr_audio_engine_t *engine, const char *id,
                                  unsigned min_blocks, unsigned initial_blocks, unsigned max_blocks);
unsigned rr_audio_engine_jitter_target_ms(rr_audio_engine_t *engine, const char *id);
/* Retune one registered producer without replacing the output mixer or
 * changing its route, gain or identity. FIR coefficients are prepared
 * before the engine lock is taken; publication resets only that stream's
 * incompatible queued PCM/history at an audio-buffer boundary. On failure
 * the old stream remains unchanged. Does not migrate across output buses. */
bool rr_audio_engine_replace_stream_format(rr_audio_engine_t *engine, const char *id, const rr_pcm_stream_format_t *format);
bool rr_audio_engine_stream_format(rr_audio_engine_t *engine, const char *id, rr_pcm_stream_format_t *format);
/* Lock-protected producer/mixer diagnostics. Queue counts are in mixer frames, independent of the source sample rate. No GTK or logging on the audio thread. */
typedef struct {
   rr_pcm_stream_format_t source;
   uint32_t mixer_rate_hz;
   size_t queued_frames;
   /* Actual extrema observed by the mixer after the stream first primes.
    * Unobserved startup queues are not presented as healthy PCM. */
   size_t queue_min_frames, queue_max_frames;
   bool queue_range_valid;
   uint64_t dropped_frames;
   uint64_t starvation_events;
   bool resampling;
   char route;
   bool muted; /* Independent control gate; does not rewrite the routing. */
} rr_audio_stream_status_t;
bool rr_audio_engine_stream_status(rr_audio_engine_t *engine, const char *id, rr_audio_stream_status_t *status);
/* Lifetime mixer measurements, unaffected by periodic diagnostic resets.
 * Input counts source-clock frames accepted across all inputs; output
 * counts active output-clock frames. Queue depth is the largest currently
 * routed input queue (not a sum of parallel queues). Range is the extrema
 * across observed routed input queues, at the mixer clock. */
typedef struct {
   uint32_t rate_hz;
   uint64_t input_frames, output_frames, dropped_frames, starvation_events;
   size_t queued_frames, queue_min_frames, queue_max_frames;
   bool queue_known, queue_range_valid;
} rr_audio_mixer_observation_t;
bool rr_audio_engine_mixer_observation(rr_audio_engine_t *engine, rr_audio_mixer_observation_t *out);

/* Control-thread diagnostic snapshot of the worst-starved, explicitly
 * routed PCM producers during the current observation window.
 * Source identity is copied; no pointers into live mixer state escape.
 * The optional reset clears only these diagnostics, never PCM/route state.
 * The returned output contains up to capacity highest-underrun producers. */
typedef struct {
   char source[128];
   uint64_t underrun_blocks, rebuffer_blocks, starvation_events;
   uint64_t overflow_frames; /* dropped oldest PCM in this stream's bounded queue */
   size_t queued_frames;
   char route;
} rr_audio_source_health_t;
size_t rr_audio_engine_source_health(rr_audio_engine_t *engine,
                                    rr_audio_source_health_t *out,
                                    size_t capacity, bool reset);

/* Transactionally move a group of registered sources to a different mixer.
 * Preserve source identity, route and input gains; reset old-clock PCM and
 * conversion history. On any missing/duplicate/conflicting stream or changed
 * source format, neither mixer is mutated. FIR tables are prepared before
 * locking; the caller must quiesce/serialize source dispatch and associated
 * effect graph publication across this operation. No implicit TX/PTT change.
 * Retune source formats separately before migration if required. */
/* Variant allowing each source to change its declared PCM format in the
 * same atomic handoff. Formats are source-native, not destination clocks.
 * from==to applies a batch *source-format-only* reconfiguration in a single
 * mixer critical section. This requires formats!=NULL; the no-format move
 * wrapper still rejects from==to. On failure no registration/format/FIR
 * changes occur. The caller must quiesce producer dispatch for all ids. */
bool rr_audio_engine_migrate_streams_formats(rr_audio_engine_t *from, rr_audio_engine_t *to,
                                             const char *const *ids,
                                             const rr_pcm_stream_format_t *formats,
                                             size_t count);
bool rr_audio_engine_migrate_streams(rr_audio_engine_t *from, rr_audio_engine_t *to,
                                     const char *const *ids, size_t count);
void rr_audio_engine_remove_stream(rr_audio_engine_t *engine, const char *id);
/* Legacy push consumes mono native-clock S16 frames only. */
bool rr_audio_engine_push(rr_audio_engine_t *engine, const char *id, const int16_t *pcm, size_t count);
/* Push interleaved PCM in the stream's REGISTERED format; frames are sample frames, not individual interleaved channel values. Input is copied. Format/rate are
 * internal transport metadata, not listening codec choices. */
bool rr_audio_engine_push_pcm(rr_audio_engine_t *engine, const char *id, const void *interleaved, size_t frames);
/* Feed one source-native PCM chunk to multiple independent mixers.
 * Matching source formats, destination clocks and FIR histories reuse one
 * conversion. Different histories are converted independently. Each
 * consumer retains its own buffer, gain and route. The producer owns
 * graph-edit synchronization for the duration of this call. */
size_t rr_audio_engine_push_pcm_fanout(rr_audio_engine_t *const *engines, size_t count,
                                      const char *id, const void *interleaved, size_t frames);
/* Transient control mute. Flush buffered PCM on assertion so unmute cannot
 * replay voice or old audio; preserve L/R route and source registration. */
bool rr_audio_engine_stream_mute(rr_audio_engine_t *engine, const char *id, bool muted);
bool rr_audio_engine_route(rr_audio_engine_t *engine, const char *id, char route);
void rr_audio_engine_gain(rr_audio_engine_t *engine, unsigned channel, int percent);
/* Update both route gains under one lock to avoid mixed revisions. */
void rr_audio_engine_gains(rr_audio_engine_t *engine, int left_percent, int right_percent);
/* Independent L/R trims at the mixer's output and the playback sink's input. These apply after source output trims, before listening volume. */
bool rr_audio_engine_port_gain(rr_audio_engine_t *engine, bool sink_input, unsigned channel, double db);
double rr_audio_engine_port_gain_get(rr_audio_engine_t *engine, bool sink_input, unsigned channel);
/* Pre-master-gain mixer input trim, independently for each destination ear.
 * 0 dB is unity and the initial setting for every new stream. */
bool rr_audio_engine_input_gain(rr_audio_engine_t *engine, const char *id, unsigned channel, double db);
double rr_audio_engine_input_gain_get(rr_audio_engine_t *engine, const char *id, unsigned channel);
/* Clear EOF state and any old PCM before beginning another finite playback. */
bool rr_audio_engine_reset_stream(rr_audio_engine_t *engine, const char *id);
/* Discard ALL buffered PCM and FIR history during graph publication.
 * Existing stream identities, gains, and routes remain unchanged. */
void rr_audio_engine_reset_all(rr_audio_engine_t *engine);
/* Change a live stream's destination without flushing its buffered PCM. */
bool rr_audio_engine_route_preserve(rr_audio_engine_t *engine, const char *id, char route);
/* Allow a finite source to finish even with less than the startup prebuffer. */
void rr_audio_engine_finish_stream(rr_audio_engine_t *engine, const char *id);
size_t rr_audio_engine_pending(rr_audio_engine_t *engine, const char *id);
void rr_audio_engine_stats(rr_audio_engine_t *engine, rr_audio_engine_stats_t *out, bool reset);
#endif
