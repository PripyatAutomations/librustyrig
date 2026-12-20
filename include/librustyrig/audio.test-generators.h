// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_AUDIO_TEST_GENERATORS_H
#define LIBRUSTYRIG_AUDIO_TEST_GENERATORS_H
/* Allocation-free PCM test sources, usable by server or client graph workers.
 * Produces signed interleaved 16-bit PCM. Generator output has no PTT side
 * effects; only an explicit PCM cable may carry samples to a destination.
 * Include in exactly one processing context per independent generator state. */
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef enum {
   RR_TESTGEN_SINE,
   RR_TESTGEN_TWO_TONE,
   RR_TESTGEN_SWEEP,
   RR_TESTGEN_WHITE,
   RR_TESTGEN_PINK,
   RR_TESTGEN_SILENCE
} rr_testgen_kind_t;

/* Shared palette metadata for client and server. The type and default
 * settings are an executable PCM generator contract, not permission to
 * create audio routes or activate PTT. */
static inline const char *rr_testgen_kind_label(rr_testgen_kind_t kind) {
   switch (kind) {
   case RR_TESTGEN_SINE:     return "Sine Wave";
   case RR_TESTGEN_TWO_TONE: return "Two-Tone Test";
   case RR_TESTGEN_SWEEP:    return "Frequency Sweep";
   case RR_TESTGEN_WHITE:    return "White Noise";
   case RR_TESTGEN_PINK:     return "Pink Noise";
   case RR_TESTGEN_SILENCE:  return "Silence";
   default:                  return NULL;
   }
}
/* Stable URI for graph-backed, software-only PCM capture sources:
 * testgen:<kind>:<positive instance number>. A distinct ID owns each
 * generator state and only an explicit graph cable activates its worker. */
static inline const char *rr_testgen_kind_id(rr_testgen_kind_t kind) {
   switch (kind) {
   case RR_TESTGEN_SINE: return "sine";
   case RR_TESTGEN_TWO_TONE: return "two-tone";
   case RR_TESTGEN_SWEEP: return "sweep";
   case RR_TESTGEN_WHITE: return "white";
   case RR_TESTGEN_PINK: return "pink";
   case RR_TESTGEN_SILENCE: return "silence";
   default: return NULL;
   }
}
static inline bool rr_testgen_source_parse(const char *source,
                                            rr_testgen_kind_t *kind) {
   if (!source || !kind) return false;
   const char *prefix = "testgen:";
   for (unsigned k = RR_TESTGEN_SINE; k <= RR_TESTGEN_SILENCE; k++) {
      const char *name = rr_testgen_kind_id((rr_testgen_kind_t)k);
      const size_t n = strlen(name);
      if (strncmp(source, prefix, strlen(prefix)) ||
          strncmp(source + strlen(prefix), name, n) ||
          source[strlen(prefix) + n] != ':') continue;
      const char *id = source + strlen(prefix) + n + 1;
      if (!*id || *id == '0') return false;
      for (const char *p = id; *p; p++)
         if (*p < '0' || *p > '9') return false;
      *kind = (rr_testgen_kind_t)k;
      return true;
   }
   return false;
}
static inline unsigned rr_testgen_kind_count(void) {
   return (unsigned)RR_TESTGEN_SILENCE + 1u;
}
typedef struct {
   rr_testgen_kind_t kind;
   unsigned rate, channels;
   double level, frequency, secondary_frequency, sweep_end, sweep_seconds;
   double phase, phase2, sweep_position;
   double pink[7];
   uint32_t random_state;
} rr_testgen_t;

static inline bool rr_testgen_init(rr_testgen_t *g, rr_testgen_kind_t kind,
                                   unsigned rate, unsigned channels) {
   if (!g || (rate != 16000 && rate != 44100 && rate != 48000) ||
       (channels != 1 && channels != 2) || kind > RR_TESTGEN_SILENCE)
      return false;
   *g = (rr_testgen_t){0};
   g->kind = kind;
   g->rate = rate;
   g->channels = channels;
   g->level = 0.10; /* intentionally quiet until an operator adjusts gain */
   /* A practical default for transmitter two-tone IMD checks.
    * Each independent instance can override both values. */
   g->frequency = kind == RR_TESTGEN_TWO_TONE ? 700. : 1000.;
   g->secondary_frequency = 1900.;
   g->sweep_end = 3000.;
   g->sweep_seconds = 5.;
   g->random_state = 0x4a3c192du;
   return true;
}
static inline bool rr_testgen_configure(rr_testgen_t *g, double level,
                                        double frequency, double secondary,
                                        double sweep_end, double sweep_seconds) {
   if (!g || !g->rate || !isfinite(level) || level < 0. || level > 1. ||
       !isfinite(frequency) || frequency < 1. || frequency >= g->rate * .45 ||
       !isfinite(secondary) || secondary < 1. || secondary >= g->rate * .45 ||
       !isfinite(sweep_end) || sweep_end < 1. || sweep_end >= g->rate * .45 ||
       !isfinite(sweep_seconds) || sweep_seconds < .1 || sweep_seconds > 600.)
      return false;
   g->level = level;
   g->frequency = frequency;
   g->secondary_frequency = secondary;
   g->sweep_end = sweep_end;
   g->sweep_seconds = sweep_seconds;
   return true;
}
static inline double rr_testgen_white(rr_testgen_t *g) {
   g->random_state = g->random_state * UINT32_C(1664525) + UINT32_C(1013904223);
   return (double)(g->random_state >> 8) / 8388608. - 1.;
}
static inline double rr_testgen_sample(rr_testgen_t *g) {
   const double pi2 = 6.2831853071795864769;
   double v = 0.;
   switch (g->kind) {
   case RR_TESTGEN_SINE:
      v = sin(pi2 * g->phase);
      break;
   case RR_TESTGEN_TWO_TONE:
      v = .5 * (sin(pi2 * g->phase) + sin(pi2 * g->phase2));
      break;
   case RR_TESTGEN_SWEEP:
      v = sin(pi2 * g->phase);
      break;
   case RR_TESTGEN_WHITE:
      v = rr_testgen_white(g);
      break;
   case RR_TESTGEN_PINK: {
      /* Paul Kellet's economical pinking filter; scale conservatively. */
      const double w = rr_testgen_white(g);
      g->pink[0] = .99886 * g->pink[0] + w * .0555179;
      g->pink[1] = .99332 * g->pink[1] + w * .0750759;
      g->pink[2] = .96900 * g->pink[2] + w * .1538520;
      g->pink[3] = .86650 * g->pink[3] + w * .3104856;
      g->pink[4] = .55000 * g->pink[4] + w * .5329522;
      g->pink[5] = -.7616 * g->pink[5] - w * .0168980;
      v = (g->pink[0] + g->pink[1] + g->pink[2] + g->pink[3] +
           g->pink[4] + g->pink[5] + g->pink[6] + w * .5362) * .11;
      g->pink[6] = w * .115926;
      break;
   }
   case RR_TESTGEN_SILENCE:
      break;
   }
   if (g->kind == RR_TESTGEN_SINE || g->kind == RR_TESTGEN_TWO_TONE ||
       g->kind == RR_TESTGEN_SWEEP) {
      double hz = g->frequency;
      if (g->kind == RR_TESTGEN_SWEEP) {
         const double fraction = g->sweep_position / (g->sweep_seconds * g->rate);
         hz += (g->sweep_end - hz) * fraction;
         g->sweep_position += 1.;
         if (g->sweep_position >= g->sweep_seconds * g->rate)
            g->sweep_position = 0.;
      }
      g->phase += hz / g->rate;
      if (g->phase >= 1.)
         g->phase -= 1.;
      if (g->kind == RR_TESTGEN_TWO_TONE) {
         g->phase2 += g->secondary_frequency / g->rate;
         if (g->phase2 >= 1.)
            g->phase2 -= 1.;
      }
   }
   return v;
}
/* Caller provides frames * channels samples. Zero level still advances phase
 * and the noise filter, avoiding a discontinuity when level is restored. */
static inline bool rr_testgen_render(rr_testgen_t *g, int16_t *out, size_t frames) {
   if (!g || !g->rate || !out || (g->channels != 1 && g->channels != 2))
      return false;
   for (size_t i = 0; i < frames; ++i) {
      double value = rr_testgen_sample(g) * g->level;
      if (value > 1.) value = 1.;
      if (value < -1.) value = -1.;
      const int16_t pcm = (int16_t)lrint(value * 32767.);
      for (unsigned ch = 0; ch < g->channels; ++ch)
         out[i * g->channels + ch] = pcm;
   }
   return true;
}
#endif
