// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/audio.processors.h>
#include <math.h>
#include <string.h>

static float bounded(float v, float low, float high) {
   return isfinite(v) ? fminf(high, fmaxf(low, v)) : low;
}
static float coefficient(float ms, unsigned rate) {
   if (ms <= 0.f || !rate) {
      return 1.f;
   }
   return -expm1f(-1000.f / (ms * (float)rate));
}
static float dbfs(float rms) {
   return 20.f * log10f(fmaxf(rms, 1e-9f));
}
void rr_audio_gate_init(rr_audio_gate_t *g, unsigned rate, unsigned channels) {
   if (!g) {
      return;
   }
   memset(g, 0, sizeof(*g));
   g->sample_rate = rate;
   g->channels = channels;
   rr_audio_gate_set(g, -36.f, -42.f, 5.f, 100.f, 150.f);
}
void rr_audio_gate_set(rr_audio_gate_t *g, float open_db, float close_db, float attack_ms, float release_ms, float hang_ms) {
   if (!g) {
      return;
   }
   g->threshold_open_db = bounded(open_db, -120.f, 20.f);
   g->threshold_close_db = bounded(close_db, -120.f, g->threshold_open_db);
   g->attack_ms = bounded(attack_ms, 0.f, 5000.f);
   g->release_ms = bounded(release_ms, 0.f, 5000.f);
   g->hang_ms = bounded(hang_ms, 0.f, 10000.f);
   g->meter_coeff = coefficient(10.f, g->sample_rate);
   g->attack_coeff = coefficient(g->attack_ms, g->sample_rate);
   g->release_coeff = coefficient(g->release_ms, g->sample_rate);
}
void rr_audio_squelch_set(rr_audio_gate_t *g, float open_level, float close_level) {
   if (!g) {
      return;
   }
   /* External control is represented as normalized linear level but uses
    * the same gate envelope and thresholds as the RMS noise gate. */
   float on = bounded(open_level, 0.00001f, 1.f);
   float off = bounded(close_level, 0.00001f, on);
   g->threshold_open_db = dbfs(on);
   g->threshold_close_db = dbfs(off);
}
/* One state transition per PCM frame. Noise gate and externally controlled
 * squelch intentionally share this envelope, hysteresis and hang timer. */
static float gate_frame(rr_audio_gate_t *g, const float *sample, float control) {
   float peak = 0.f;
   for (unsigned ch = 0; ch < g->channels; ch++) {
      float v = sample[ch];
      peak = fmaxf(peak, fabsf(isfinite(v) ? v : 0.f));
   }
   float signal = control >= 0.f ? bounded(control, 0.f, 1.f) : peak;
   g->energy += (signal - g->energy) * g->meter_coeff;
   float measured = dbfs(g->energy);
   unsigned maxhang = (unsigned)(g->hang_ms * .001f * g->sample_rate);
   if (measured >= g->threshold_open_db) {
      g->open = true;
      g->hang_frames = maxhang;
   } else if (g->open && measured >= g->threshold_close_db) {
      g->hang_frames = maxhang;
   } else if (g->hang_frames) {
      g->hang_frames--;
   } else {
      g->open = false;
   }
   float target = g->open ? 1.f : 0.f;
   g->gain += (target - g->gain) * (g->open ? g->attack_coeff : g->release_coeff);
   g->gain = bounded(g->gain, 0.f, 1.f);
   return g->gain;
}
float rr_audio_gate_process(rr_audio_gate_t *g, const float *in, float *out, size_t frames, float control) {
   if (!g || !in || !out || !g->sample_rate || (g->channels != 1 && g->channels != 2)) {
      return 0.f;
   }
   for (size_t f = 0; f < frames; f++) {
      size_t base = f * g->channels;
      float gain = gate_frame(g, in + base, control);
      for (unsigned ch = 0; ch < g->channels; ch++) {
         float v = in[base + ch];
         out[base + ch] = (isfinite(v) ? v : 0.f) * gain;
      }
   }
   return g->gain;
}
void rr_audio_switch_init(rr_audio_switch_t *sw, unsigned rate, unsigned channels) {
   if (!sw) {
      return;
   }
   memset(sw, 0, sizeof(*sw));
   sw->sample_rate = rate;
   sw->channels = channels;
   rr_audio_switch_set(sw, .6f, .4f, 5.f);
}
void rr_audio_switch_set(rr_audio_switch_t *sw, float on, float off, float fade_ms) {
   if (!sw) {
      return;
   }
   sw->on_threshold = bounded(on, 0.f, 1.f);
   sw->off_threshold = bounded(off, 0.f, sw->on_threshold);
   sw->crossfade_ms = bounded(fade_ms, 0.f, 1000.f);
}
void rr_audio_switch_process(rr_audio_switch_t *sw, const float *a, const float *b, float *out, size_t frames, float select) {
   if (!sw || !a || !b || !out || !sw->sample_rate || (sw->channels != 1 && sw->channels != 2)) {
      return;
   }
   select = bounded(select, 0.f, 1.f);
   if (select >= sw->on_threshold) {
      sw->select_b = true;
   } else if (select <= sw->off_threshold) {
      sw->select_b = false;
   }
   float change = sw->crossfade_ms > 0.f ? fminf(1.f, 1000.f / (sw->crossfade_ms * sw->sample_rate)) : 1.f;
   for (size_t f = 0; f < frames; f++) {
      float target = sw->select_b ? 1.f : 0.f;
      sw->blend += bounded(target - sw->blend, -change, change);
      for (unsigned ch = 0; ch < sw->channels; ch++) {
         size_t k = f * sw->channels + ch;
         float av = isfinite(a[k]) ? a[k] : 0.f;
         float bv = isfinite(b[k]) ? b[k] : 0.f;
         out[k] = av * (1.f - sw->blend) + bv * sw->blend;
      }
   }
}
/* Independent low-level, gently colored noise source. A first-order LP
 * softens harsh white noise while a slow high-pass removes DC buildup.
 * All state is per instance, so different soundboards/mixers do not correlate. */
static uint32_t comfort_next(rr_comfort_noise_t *noise) {
   uint32_t x = noise->rng;
   x ^= x << 13;
   x ^= x >> 17;
   x ^= x << 5;
   noise->rng = x;
   return x;
}
void rr_comfort_noise_init(rr_comfort_noise_t *noise, unsigned rate, unsigned channels, uint32_t seed) {
   if (!noise) {
      return;
   }
   memset(noise, 0, sizeof(*noise));
   noise->sample_rate = rate;
   noise->channels = channels;
   noise->rng = seed ? seed : 0x5ec8f159u;
   rr_comfort_noise_set(noise, -48.f, 80.f);
}
void rr_comfort_noise_set(rr_comfort_noise_t *noise, float level_db, float fade_ms) {
   if (!noise) {
      return;
   }
   /* Prevent an accidentally loud noise bed: comfort noise is limited to
    * -18 dBFS even when driven from a script or patched control. */
   noise->level_db = bounded(level_db, -100.f, -18.f);
   noise->fade_ms = bounded(fade_ms, 0.f, 5000.f);
}
void rr_comfort_noise_process(rr_comfort_noise_t *noise, float *out, size_t frames, bool enabled) {
   if (!noise || !out || !noise->sample_rate || (noise->channels != 1 && noise->channels != 2)) {
      return;
   }
   float step = coefficient(noise->fade_ms, noise->sample_rate);
   float amplitude = powf(10.f, noise->level_db / 20.f);
   for (size_t i = 0; i < frames; i++) {
      noise->gain += ((enabled ? 1.f : 0.f) - noise->gain) * step;
      /* Fade gain is already bounded by a first order envelope. */
      noise->gain = bounded(noise->gain, 0.f, 1.f);
      /* One shaped frame is reused for both channels and all fanouts. */
      float white = (float)((comfort_next(noise) >> 8) * (1.0 / 8388608.0) - 1.0);
      noise->lowpass[0] += .18f * (white - noise->lowpass[0]);
      noise->dc[0] += .002f * (noise->lowpass[0] - noise->dc[0]);
      for (unsigned ch = 0; ch < noise->channels; ch++) {
         out[i * noise->channels + ch] = (noise->lowpass[0] - noise->dc[0]) * amplitude * noise->gain;
      }
   }
}
void rr_audio_squelch_comfort(rr_comfort_noise_t *noise, const rr_audio_gate_t *gate, float *pcm, size_t frames, bool enabled) {
   if (!noise || !gate || !pcm || noise->channels != gate->channels || noise->sample_rate != gate->sample_rate) {
      return;
   }
   float step = coefficient(noise->fade_ms, noise->sample_rate);
   float amplitude = powf(10.f, noise->level_db / 20.f);
   for (size_t i = 0; i < frames; i++) {
      /* External enabled flag allows a standalone comfort-noise source.
       * For the squelch blend, the detector's open state controls it. */
      float target = (enabled && !gate->open) ? 1.f : 0.f;
      noise->gain += (target - noise->gain) * step;
      noise->gain = bounded(noise->gain, 0.f, 1.f);
      /* One shaped frame is reused for both channels and all fanouts. */
      float white = (float)((comfort_next(noise) >> 8) * (1.0 / 8388608.0) - 1.0);
      noise->lowpass[0] += .18f * (white - noise->lowpass[0]);
      noise->dc[0] += .002f * (noise->lowpass[0] - noise->dc[0]);
      for (unsigned ch = 0; ch < noise->channels; ch++) {
         const float audible = (enabled && !gate->open) ? noise->gain : 0.f;
         pcm[i * noise->channels + ch] += (noise->lowpass[0] - noise->dc[0]) * amplitude * audible;
      }
   }
}

void rr_audio_inline_gate_init(rr_audio_inline_gate_t *block, unsigned rate, unsigned channels, uint32_t seed) {
   if (!block) {
      return;
   }
   memset(block, 0, sizeof(*block));
   rr_audio_gate_init(&block->gate, rate, channels);
   rr_comfort_noise_init(&block->noise, rate, channels, seed);
   /* Preserve -48 dBFS for fixed noise; adaptive level has its own cap. */
   block->comfort_max_db = -18.f;
   /* Opt-in: traditional silence unless the operator enables CNG. */
   block->comfort_enabled = false;
   block->comfort_adaptive = true;
   block->comfort_below_db = 15.f;
}
void rr_audio_inline_gate_set_adaptive(rr_audio_inline_gate_t *block, bool enabled, float below_db) {
   if (!block) {
      return;
   }
   block->comfort_adaptive = enabled;
   block->comfort_below_db = bounded(below_db, 3.f, 36.f);
}
void rr_audio_inline_gate_set_max_level(rr_audio_inline_gate_t *block, float max_db) {
   if (!block) {
      return;
   }
   block->comfort_max_db = bounded(max_db, -100.f, -18.f);
}
float rr_audio_inline_gate_recent_db(const rr_audio_inline_gate_t *block) {
   if (!block || !block->recent_valid) {
      return -120.f;
   }
   return dbfs(sqrtf(block->recent_power));
}
void rr_audio_inline_gate_process(rr_audio_inline_gate_t *block, const float *in, float *out, size_t frames, float control) {
   if (!block || !in || !out || !block->gate.sample_rate || (block->gate.channels != 1 && block->gate.channels != 2) ||
       block->gate.sample_rate != block->noise.sample_rate || block->gate.channels != block->noise.channels) {
      return;
   }
   rr_audio_gate_t *g = &block->gate;
   rr_comfort_noise_t *noise = &block->noise;
   const float fade = coefficient(noise->fade_ms, noise->sample_rate);
   /* The noise generator is low-pass shaped; approximately 0.218 RMS
    * for a unity-amplitude white-noise source. Calibrate requested CNG
    * RMS accordingly, but always honor the configured safety ceiling. */
   const float cap = powf(10.f, (block->comfort_adaptive ? block->comfort_max_db : noise->level_db) / 20.f);
   const float tracking = coefficient(1200.f, g->sample_rate);
   for (size_t f = 0; f < frames; f++) {
      size_t base = f * g->channels;
      float gain = gate_frame(g, in + base, control);
      /* Only learn from actual audio while the gate is decisively open.
       * Freeze the held value across the closed/silent interval; otherwise
       * the CNG floor would fall continuously toward absolute silence. */
      if (g->open && gain > .98f) {
         float power = 0.f;
         for (unsigned ch = 0; ch < g->channels; ch++) {
            float s = bounded(in[base + ch], -1.f, 1.f);
            power += s * s;
         }
         power /= (float)g->channels;
         if (power > 1e-7f) {
            if (!block->recent_valid) {
               block->recent_power = power;
               block->recent_valid = true;
            } else {
               block->recent_power += tracking * (power - block->recent_power);
            }
         }
      }
      float amplitude = cap;
      if (block->comfort_adaptive && !block->recent_valid) {
         /* Avoid the safety ceiling becoming a loud startup noise bed:
          * there is no prior audio to establish a listening level yet. */
         amplitude = fminf(cap, powf(10.f, -48.f / 20.f));
      }
      if (block->comfort_adaptive && block->recent_valid) {
         float wanted = sqrtf(block->recent_power) * powf(10.f, -block->comfort_below_db / 20.f) / .218f;
         amplitude = fminf(cap, wanted);
      }
      /* Do not inject the comfort-noise bed into a fresh speech/talker
       * signal while the detector is still opening its smoothed envelope.
       * Its fade gain may decay internally, but valid incoming audio
       * must not contain a leftover noise tail. */
      float level = control >= 0.f ? bounded(control, 0.f, 1.f) : 0.f;
      if (control < 0.f) {
         for (unsigned ch = 0; ch < g->channels; ch++)
            level = fmaxf(level, fabsf(isfinite(in[base + ch]) ? in[base + ch] : 0.f));
      }
      const bool incoming_signal = dbfs(level) >= g->threshold_open_db;
      const bool cng_closed = block->comfort_enabled && !g->open && !incoming_signal;
      float target = cng_closed ? (1.f - gain) : 0.f;
      noise->gain += (target - noise->gain) * fade;
      noise->gain = bounded(noise->gain, 0.f, 1.f);
      /* Linked stereo uses the same generated bed for left and right. */
      float white = (float)((comfort_next(noise) >> 8) * (1.0 / 8388608.0) - 1.0);
      noise->lowpass[0] += .18f * (white - noise->lowpass[0]);
      noise->dc[0] += .002f * (noise->lowpass[0] - noise->dc[0]);
      for (unsigned ch = 0; ch < g->channels; ch++) {
         float input = in[base + ch];
         float bed = cng_closed ? (noise->lowpass[0] - noise->dc[0]) * amplitude * noise->gain : 0.f;
         out[base + ch] = (isfinite(input) ? input : 0.f) * gain + bed;
      }
   }
}

void rr_audio_limiter_init(rr_audio_limiter_t *limiter, unsigned rate, unsigned channels) {
   if (!limiter) {
      return;
   }
   memset(limiter, 0, sizeof(*limiter));
   limiter->sample_rate = rate;
   limiter->channels = channels;
   limiter->gain = 1.f;
   rr_audio_limiter_set(limiter, RR_AUDIO_LIMITER, -1.f, 80.f);
}
void rr_audio_limiter_set(rr_audio_limiter_t *limiter, rr_audio_limit_mode_t mode, float ceiling_db, float release_ms) {
   if (!limiter) {
      return;
   }
   limiter->mode = (mode == RR_AUDIO_CLIP_HARD || mode == RR_AUDIO_CLIP_SOFT) ? mode : RR_AUDIO_LIMITER;
   limiter->ceiling_db = bounded(ceiling_db, -40.f, 0.f);
   limiter->release_ms = bounded(release_ms, 0.f, 5000.f);
}
void rr_audio_limiter_process(rr_audio_limiter_t *limiter, const float *input, float *output, size_t frames) {
   if (!limiter || !input || !output || !limiter->sample_rate || (limiter->channels != 1 && limiter->channels != 2)) {
      return;
   }
   float ceiling = powf(10.f, limiter->ceiling_db / 20.f);
   float release = coefficient(limiter->release_ms, limiter->sample_rate);
   for (size_t f = 0; f < frames; f++) {
      size_t base = f * limiter->channels;
      float peak = 0.f;
      for (unsigned ch = 0; ch < limiter->channels; ch++) {
         float v = input[base + ch];
         peak = fmaxf(peak, fabsf(isfinite(v) ? v : 0.f));
      }
      if (limiter->mode == RR_AUDIO_LIMITER) {
         float needed = peak > ceiling ? ceiling / peak : 1.f;
         if (needed < limiter->gain) {
            limiter->gain = needed; /* Instant sample-peak attack. */
         } else {
            limiter->gain += (needed - limiter->gain) * release;
         }
      }
      for (unsigned ch = 0; ch < limiter->channels; ch++) {
         float v = input[base + ch];
         v = isfinite(v) ? v : 0.f;
         if (limiter->mode == RR_AUDIO_LIMITER) {
            output[base + ch] = v * limiter->gain;
         } else if (limiter->mode == RR_AUDIO_CLIP_HARD) {
            output[base + ch] = bounded(v, -ceiling, ceiling);
         } else {
            /* Continuous knee, normalized so the asymptotic peak is
             * exactly the selected ceiling, with no out-of-range PCM. */
            output[base + ch] = ceiling * tanhf(v / ceiling);
         }
      }
   }
}

void rr_speech_detector_init(rr_speech_detector_t *vad, unsigned rate) {
   if (!vad) {
      return;
   }
   memset(vad, 0, sizeof(*vad));
   vad->sample_rate = rate;
   /* Hold speech long enough for the patchbay's 250 ms status sampling. */
   vad->hang_ms = 450.f;
}
float rr_speech_detector_process(rr_speech_detector_t *vad, const float *mono, size_t frames) {
   if (!vad || !mono || !vad->sample_rate || !frames) {
      return 0.f;
   }
   double power = 0.;
   size_t crossings = 0;
   float last = 0.f;
   for (size_t i = 0; i < frames; i++) {
      float v = bounded(mono[i], -1.f, 1.f);
      power += (double)v * v;
      if (i && ((v > 0.f) != (last > 0.f))) {
         crossings++;
      }
      last = v;
   }
   float rms = sqrtf((float)(power / frames));
   /* Quiet AM/SSB speech may be around -45 to -55 dBFS. The former
    * -55 dBFS floor and narrow ZCR window frequently reported NO SPEECH
    * despite an audible QSO. Bias toward low-level voiced speech, while
    * suppressing broadband hiss with excessive zero-crossing rates.
    * This remains a heuristic, not a calibrated VAD probability. */
   float energy = bounded((dbfs(rms) + 70.f) / 42.f, 0.f, 1.f);
   float zcr = (float)crossings / (float)frames;
   float speech_band = bounded((zcr - .004f) / .045f, 0.f, 1.f) * bounded((.33f - zcr) / .15f, 0.f, 1.f);
   float estimate = energy * (.20f + .80f * speech_band);
   float weight = bounded((float)frames / (vad->sample_rate * .08f), 0.f, 1.f);
   if (estimate > vad->score) {
      vad->score += weight * (estimate - vad->score);
      vad->hang_frames = (unsigned)(vad->hang_ms * .001f * vad->sample_rate);
   } else if (vad->hang_frames > frames) {
      vad->hang_frames -= (unsigned)frames;
   } else {
      vad->hang_frames = 0;
      vad->score += weight * .5f * (estimate - vad->score);
   }
   vad->score = bounded(vad->score, 0.f, 1.f);
   return vad->score;
}
rr_speech_level_t rr_speech_level(float score) {
   score = bounded(score, 0.f, 1.f);
   if (score < .2f) {
      return RR_SPEECH_NONE;
   }
   if (score < .5f) {
      return RR_SPEECH_MAYBE;
   }
   if (score < .65f) {
      return RR_SPEECH_PROBABLY;
   }
   if (score < .85f) {
      return RR_SPEECH_YES;
   }
   return RR_SPEECH_DEFINITELY;
}
const char *rr_speech_level_name(rr_speech_level_t level) {
   switch (level) {
      case RR_SPEECH_NONE:
         return "Not Speech";
      case RR_SPEECH_MAYBE:
         return "Maybe Speech";
      case RR_SPEECH_PROBABLY:
         return "Probably Speech";
      case RR_SPEECH_YES:
         return "Speech";
      case RR_SPEECH_DEFINITELY:
         return "Definitely Speech";
      default:
         return "Unknown";
   }
}

/* Spectral acquisition every 20 ms (16 kHz mono, Hann window).
 * Six independent tracks with separate CW and continuous-carrier tails.
 * Retain inactive tracks for 120s: two familiar-pitch windows reacquire
 * immediately, without retaining the old notch indefinitely. */
#define AN_RATE 16000u
#define AN_WIN 320u
#define AN_HISTORY_WINDOWS 6000u
static void autonotch_coeff(rr_audio_notch_track_t *t,float hz) {
   const float omega=6.283185307179586f*hz/(float)AN_RATE;
   /* A slightly wider pole spacing covers real-world chirp/drift without
    * ducking the surrounding audio. Notch depth is still set by the
    * reduction control, not the filter bandwidth. */
   const float cs=cosf(omega),alpha=sinf(omega)/70.f,inv=1.f/(1.f+alpha);
   t->b0=inv;t->b1=-2.f*cs*inv;t->b2=inv;
   t->a1=-2.f*cs*inv;t->a2=(1.f-alpha)*inv;
   t->z1=t->z2=0.f;
   t->hz=hz;
}
/* Retune a held notch gradually as the detected CW pitch wanders.
 * Rebuilding from a fresh center on every 20ms detection window reset
 * the IIR history and let the beeps leak through during each reacquisition.
 * Limit the step and retain finite filter history; the existing fail-open
 * guard still retires a track if its IIR becomes unstable. */
static void autonotch_follow(rr_audio_notch_track_t *t,float hz) {
   const float delta=bounded(hz-t->hz,-4.f,4.f);
   if(fabsf(delta)<1.5f) return;
   const float z1=t->z1,z2=t->z2;
   autonotch_coeff(t,t->hz+delta);
   t->z1=z1;t->z2=z2;
}
void rr_audio_autonotch_init(rr_audio_autonotch_t *n) {
   if (!n) return;
   memset(n,0,sizeof(*n));
   n->cw_enabled=true;
   n->carrier_enabled=true;
   n->cw_tail_ms=n->hold_ms=8000.f;
   n->carrier_tail_ms=45000.f;
   n->cw_detect_ms=60.f; /* minimum tone element after a second CW burst */
   n->carrier_detect_ms=400.f;
   n->max_cw=4;
   n->max_carriers=2;
   n->sensitivity=5.f;
   for(unsigned i=0;i<AN_WIN;i++)
      n->hann[i]=.5f-.5f*cosf(6.283185307179586f*i/(AN_WIN-1));
   for(unsigned bin=7;bin<=60;bin++)
      n->goertzel_coeff[bin]=2.f*cosf(6.283185307179586f*bin/AN_WIN);
}
static void autonotch_seen(rr_audio_autonotch_t *n,float hz,bool strong,float peak_power) {
   rr_audio_notch_track_t *t=NULL;
   float nearest=33.f;
   for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++) {
      rr_audio_notch_track_t *v=&n->tracks[i];
      const float distance=fabsf(v->hz-hz);
      if(v->hz>0.f && v->age_windows<AN_HISTORY_WINDOWS &&
         distance<nearest) {
         t=v;
         nearest=distance;
      }
   }
   if(!t) {
      for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++) {
         rr_audio_notch_track_t *v=&n->tracks[i];
         if (v->hz==0.f || v->age_windows>=AN_HISTORY_WINDOWS) {
            t=v;
            break;
         }
      }
   }
   if(!t) {
      /* The six detectors are also candidate/history slots. Without
       * reclamation, six unrelated early peaks can monopolize the entire
       * bank for the full 120-second history timeout, so later CW is
       * detected in the waterfall but cannot acquire a working notch.
       * Prefer forgotten candidates; only sacrifice a long-unobserved
       * held notch if every other slot is occupied. Never steal a
       * recently observed/active tone. */
      unsigned best_age=0;
      for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++) {
         rr_audio_notch_track_t *v=&n->tracks[i];
         if(v->mode==0 && !v->hold_frames &&
            v->age_windows>=50 && v->age_windows>=best_age) {
            best_age=v->age_windows;
            t=v;
         }
      }
      if(!t) {
         best_age=0;
         for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++) {
            rr_audio_notch_track_t *v=&n->tracks[i];
            if(!v->hold_frames && v->age_windows>=50 &&
               v->age_windows>=best_age) {
               best_age=v->age_windows;
               t=v;
            }
         }
      }
      if(!t) return; /* All six held notches are still protected. */
   }
   const bool remembered=t->hz>0.f && t->age_windows>2 &&
                          t->age_windows<AN_HISTORY_WINDOWS && !t->hold_frames;
   if(!t->hz || fabsf(t->hz-hz)>16.f || t->age_windows>=AN_HISTORY_WINDOWS) {
      memset(t,0,sizeof(*t));
      autonotch_coeff(t,hz);
   }
   /* Slowly track the nuisance pitch instead of leaving a narrow fixed
    * notch behind as it drifts. A new candidate is already centered. */
   if(t->hold_frames && t->mode) autonotch_follow(t,hz);
   if(remembered) t->history_reacquire=true;
   t->observed=true;
   t->age_windows=0;
   t->peak_power=peak_power;
   if(t->off_windows>=2) t->on_windows=0;
   t->off_windows=0;
   if(t->on_windows<10000) t->on_windows++;
   if(t->on_windows==3 && t->bursts<255) t->bursts++;
   if(strong) {
      if(t->steady_windows<10000) t->steady_windows++;
   } else if(t->steady_windows) {
      t->steady_windows--;
   }
   unsigned mode=0;
   /* Higher sensitivity acquires shorter interruptions and steadier
    * carriers sooner, while retaining the existing mode/capacity rules. */
   const float responsiveness=exp2f((5.f-bounded(n->sensitivity,0.f,10.f))*.20f);
   const unsigned cw_windows=(unsigned)ceilf(bounded(n->cw_detect_ms*responsiveness,40.f,2000.f)/20.f);
   const unsigned carrier_windows=(unsigned)ceilf(bounded(n->carrier_detect_ms*responsiveness,100.f,10000.f)/20.f);
   if(n->cw_enabled && t->bursts>=2 && t->on_windows>=cw_windows) mode=1;
   if(n->carrier_enabled && strong && t->steady_windows>=carrier_windows) mode=2;
   /* Remembered notch needs two consecutive windows at the same pitch,
    * not a single random spectral peak. */
   if(!mode && t->history_reacquire && t->on_windows>=2) {
      if(t->mode==1 && n->cw_enabled) mode=1;
      if(t->mode==2 && n->carrier_enabled) mode=2;
   }
   if(!mode && t->hold_frames) {
      if(t->mode==1 && n->cw_enabled) mode=1;
      if(t->mode==2 && n->carrier_enabled) mode=2;
   }
   /* Both limits count only currently held tracks, not remembered/idle
    * candidates; a CW track switching to steady-carrier mode also releases
    * its former quota. Limits do not change the global six-slot ceiling. */
   if(mode) {
      const unsigned limit=mode==1 ? n->max_cw : n->max_carriers;
      unsigned occupied=0;
      for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++) {
         const rr_audio_notch_track_t *other=&n->tracks[i];
         if(other!=t && other->hold_frames && other->mode==mode)
            occupied++;
      }
      if(occupied>=limit) mode=0;
   }
   if(mode) {
      t->history_reacquire=false;
      t->mode=mode;
      const float tail=mode==1 ? n->cw_tail_ms : n->carrier_tail_ms;
      t->hold_frames=(unsigned)(16.f*bounded(tail,100.f,120000.f));
   }
}
static void autonotch_detect(rr_audio_autonotch_t *n) {
   float powers[61]={0.f};
   float total=0.f;
   float weighted[AN_WIN];
   for(unsigned i=0;i<AN_WIN;i++)
      weighted[i]=n->window[i]*n->hann[i];
   for(unsigned bin=7;bin<=60;bin++) {
      const float coeff=n->goertzel_coeff[bin];
      float q0=0.f,q1=0.f,q2=0.f;
      for(unsigned i=0;i<AN_WIN;i++) {
         q0=weighted[i]+coeff*q1-q2;q2=q1;q1=q0;
      }
      powers[bin]=fmaxf(0.f,q1*q1+q2*q2-coeff*q1*q2);
      total+=powers[bin];
   }
   for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++) {
      rr_audio_notch_track_t *t=&n->tracks[i];
      t->observed=false;
      if(t->hz>0.f && t->age_windows<AN_HISTORY_WINDOWS) t->age_windows++;
   }
   /* Unrecognized tones require strong evidence and repeated CW cadence.
    * Once a CW carrier is learned, a weak recurrence at that same pitch
    * can refresh the existing notch without competing with new peaks.
    * Noise alone must not refresh the track. */
   /* Scale both relative spectral purity requirements and absolute
    * power floor. The center value of five preserves prior behavior. */
   const float selectivity=exp2f((5.f-bounded(n->sensitivity,0.f,10.f))*.40f);
   if(total>.00001f*selectivity) {
      for(unsigned bin=7;bin<=60;bin++) {
         const float peak=powers[bin];
         const float left=bin>7 ? powers[bin-1] : 0.f;
         const float right=bin<60 ? powers[bin+1] : 0.f;
         if(peak<=left || peak<right) continue;
         bool learned=false;
         for(unsigned j=0;j<RR_AUDIO_AUTONOTCH_TRACKS;j++) {
            const rr_audio_notch_track_t *t=&n->tracks[j];
            if(t->mode==1 && t->hz>0.f &&
               t->age_windows<AN_HISTORY_WINDOWS &&
               fabsf(t->hz-50.f*bin)<=36.f) {
               learned=true;
               break;
            }
         }
         if(learned ? (peak<fmaxf(.00002f*selectivity,.006f*selectivity*total))
                    : (peak<.07f*selectivity*total || peak<.001f*selectivity)) continue;
         const float main=peak+left+right;
         const float background=fmaxf(0.f,total-main);
         if(!learned && (main<.18f*selectivity*total || peak<.16f*selectivity*background))
            continue;
         float offset=0.f;
         if(bin>7 && bin<60) {
            /* Hann-windowed log-power parabolic interpolation follows
             * an off-bin CW tone much more accurately than linear-power
             * interpolation (typically <1 Hz rather than 4-7 Hz error
             * on 50 Hz bin spacing). The IIR notch is narrow enough that
             * this error otherwise leaves a clearly audible beep. */
            const float lp=logf(fmaxf(left,1.e-20f));
            const float cp=logf(fmaxf(peak,1.e-20f));
            const float rp=logf(fmaxf(right,1.e-20f));
            const float curvature=lp-2.f*cp+rp;
            if(fabsf(curvature)>1.e-6f)
               offset=bounded(.5f*(lp-rp)/curvature,-.5f,.5f);
         }
         float hz=50.f*(bin+offset);
         /* Refuse nearly coincident duplicate peaks. */
         bool duplicate=false;
         for(unsigned j=0;j<RR_AUDIO_AUTONOTCH_TRACKS;j++) {
            rr_audio_notch_track_t *t=&n->tracks[j];
            if(t->observed && fabsf(t->hz-hz)<45.f) duplicate=true;
         }
         if(duplicate) continue;
         const bool strong=main>.35f*selectivity*total && peak>.24f*selectivity*total;
         autonotch_seen(n,hz,strong,peak);
      }
   }
   /* The detector can retain a held CW history at 914 Hz while a fresh
    * detection acquires the SAME wandering oscillator at 908 Hz. Both
    * notches then occupy quota and continually compete for the signal.
    * Coalesce overlapping active filters, keeping the strongest/recently
    * observed instance and freeing the stale track for another carrier. */
   for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++) {
      rr_audio_notch_track_t *a=&n->tracks[i];
      if(!a->hold_frames || !a->mode) continue;
      for(unsigned j=i+1;j<RR_AUDIO_AUTONOTCH_TRACKS;j++) {
         rr_audio_notch_track_t *b=&n->tracks[j];
         if(!b->hold_frames || !b->mode ||
            fabsf(a->hz-b->hz)>18.f) continue;
         rr_audio_notch_track_t *keep=a, *retire=b;
         if((b->observed && !a->observed) ||
            (b->observed==a->observed && b->peak_power>a->peak_power)) {
            keep=b;retire=a;
         }
         /* Keep the existing IIR and fade from the surviving track.
          * The retired track is only history, not a second active filter. */
         if (retire->hold_frames > keep->hold_frames)
            keep->hold_frames = retire->hold_frames;
         retire->hold_frames=0;
         retire->blend=0.f;
         retire->mode=0;
         retire->history_reacquire=false;
         if(retire==a) break;
      }
   }
   /* Shrinking either quota in Properties/RustyScript applies within the
    * next 20ms window. Release the weakest excess tracks, retaining their
    * frequency history for quick reacquisition if capacity returns. */
   for(unsigned mode=1;mode<=2;mode++) {
      const unsigned limit=mode==1 ? n->max_cw : n->max_carriers;
      unsigned count=0;
      for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++)
         if(n->tracks[i].mode==mode && n->tracks[i].hold_frames) count++;
      while(count>limit) {
         rr_audio_notch_track_t *weakest=NULL;
         for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++) {
            rr_audio_notch_track_t *candidate=&n->tracks[i];
            if(candidate->mode!=mode || !candidate->hold_frames) continue;
            if(!weakest || candidate->peak_power<weakest->peak_power)
               weakest=candidate;
         }
         if(!weakest) break;
         weakest->hold_frames=0;
         count--;
      }
   }
   n->active_count=0;
   n->frequency_hz=0.f;
   n->hold_frames=0;
   n->blend=0.f;
   n->cadence_bursts=0;
   for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++) {
      rr_audio_notch_track_t *t=&n->tracks[i];
      if(!t->observed) {
         if(t->off_windows<10000) t->off_windows++;
         if(t->off_windows>=2) t->on_windows=0;
         if(t->off_windows>75) t->bursts=0;
         if(t->steady_windows) t->steady_windows--;
      }
      if(t->hold_frames && ((t->mode==1 && n->cw_enabled) ||
                            (t->mode==2 && n->carrier_enabled))) {
         n->active_count++;
         if(t->hold_frames>n->hold_frames) {
            n->hold_frames=t->hold_frames;
            n->frequency_hz=t->hz;
            n->blend=t->blend;
         }
      }
      if(t->bursts>n->cadence_bursts) n->cadence_bursts=t->bursts;
      if(t->mode==1 && !n->cw_enabled) t->hold_frames=0;
      if(t->mode==2 && !n->carrier_enabled) t->hold_frames=0;
   }
   n->candidate_hz=n->frequency_hz;
   n->steady_hz=n->frequency_hz;
}
void rr_audio_autonotch_process(rr_audio_autonotch_t *n,const float *in,float *out,
                                size_t frames,float reduction_db) {
   if(!n || !in || !out) return;
   const float depth=bounded(reduction_db,0.f,120.f);
   /* 120 removes the parallel dry contribution entirely, leaving only
    * the narrow notched signal. Never zero the broadband PCM sample:
    * speech and other frequencies must continue through the filter. */
   const float dry=depth>=120.f?0.f:powf(10.f,-depth/20.f);
   for(size_t i=0;i<frames;i++) {
      const float input=isfinite(in[i]) ? bounded(in[i],-1.f,1.f) : 0.f;
      n->window[n->window_count++]=input;
      if(n->window_count==AN_WIN) {
         autonotch_detect(n);
         n->window_count=0;
      }
      float filtered=input;
      for(unsigned j=0;j<RR_AUDIO_AUTONOTCH_TRACKS;j++) {
         rr_audio_notch_track_t *t=&n->tracks[j];
         if(t->hz<=0.f) continue;
         if(t->hold_frames) t->hold_frames--;
         const bool enabled=(t->mode==1 ? n->cw_enabled : n->carrier_enabled);
         const float target=t->hold_frames && enabled && depth>0.f ? 1.f:0.f;
         t->blend+=(target-t->blend)*(target>t->blend ? .00623f:.00178f);
         if(t->blend<.00001f) continue;
         /* A bad coefficient/history must never poison every subsequent
          * PCM frame. Retire the offending track and pass the original
          * sample through, rather than letting NaNs latch a silent chain. */
         const float notch=t->b0*filtered+t->z1;
         const float z1=t->b1*filtered-t->a1*notch+t->z2;
         const float z2=t->b2*filtered-t->a2*notch;
         if(!isfinite(notch) || !isfinite(z1) || !isfinite(z2) ||
            fabsf(notch)>16.f || fabsf(z1)>16.f || fabsf(z2)>16.f) {
            t->z1=t->z2=0.f;
            t->hold_frames=0;
            t->blend=0.f;
            filtered=input;
            continue;
         }
         t->z1=z1;t->z2=z2;
         filtered+=t->blend*(1.f-dry)*(notch-filtered);
         if(!isfinite(filtered)) {
            t->z1=t->z2=0.f;
            t->hold_frames=0;
            t->blend=0.f;
            filtered=input;
         }
      }
      out[i]=isfinite(filtered)?bounded(filtered,-1.f,1.f):input;
   }
   /* Legacy status for existing scripts/inspector clients. */
   n->active_count=0;n->hold_frames=0;n->blend=0.f;n->frequency_hz=0.f;
   float strongest_power=-1.f;
   for(unsigned j=0;j<RR_AUDIO_AUTONOTCH_TRACKS;j++) {
      const rr_audio_notch_track_t *t=&n->tracks[j];
      if(t->hold_frames && t->blend>.5f) {
         n->active_count++;
         if(t->peak_power>strongest_power) {
            strongest_power=t->peak_power;
            n->blend=t->blend;n->frequency_hz=t->hz;
         }
         if(t->hold_frames>n->hold_frames) n->hold_frames=t->hold_frames;
      }
   }
}

/* Search the local spectrum including guard bins outside the requested
 * tolerance. Hann weighting and log-power interpolation distinguish an
 * off-frequency strong carrier from an actual in-band tone. */
void rr_audio_tone_detector_reset(rr_audio_tone_detector_t *d) {
   if (!d) {
      return;
   }
   d->filled = d->cursor = d->since_analysis = 0;
   d->valid = d->detected = false;
   d->detected_hz = d->purity = 0.f;
   d->level_dbfs = -120.f;
}
static bool tone_window_plan(unsigned rate, float center_hz, float tolerance_hz,
                             float minimum_dbfs, float minimum_purity,
                             unsigned *window_out, unsigned *half_out, double *step_out) {
   if (rate < 8000 || rate > 48000 || !isfinite(center_hz) ||
       !isfinite(tolerance_hz) || tolerance_hz < 5.f || tolerance_hz > 500.f ||
       !isfinite(minimum_dbfs) || minimum_dbfs < -100.f || minimum_dbfs > 0.f ||
       !isfinite(minimum_purity) || minimum_purity < 0.f || minimum_purity > 1.f) {
      return false;
   }
   const double duration = fmin(.12, fmax(.020, 2.0 / tolerance_hz));
   const unsigned window = (unsigned)ceil(duration * rate);
   const double step = (double)rate / window;
   const unsigned half = (unsigned)ceil(tolerance_hz / step) + 2;
   if (window > RR_AUDIO_TONE_WINDOW_MAX || half > 64 ||
       center_hz - half * step <= 0. || center_hz + half * step >= rate * .5) {
      return false;
   }
   *window_out = window;
   *half_out = half;
   *step_out = step;
   return true;
}
bool rr_audio_tone_detector_config_valid(unsigned rate, float center_hz, float tolerance_hz,
                                         float minimum_dbfs, float minimum_purity) {
   unsigned window, half;
   double step;
   return tone_window_plan(rate, center_hz, tolerance_hz, minimum_dbfs, minimum_purity, &window, &half, &step);
}
bool rr_audio_tone_detector_set(rr_audio_tone_detector_t *d, unsigned rate,
                                float center_hz, float tolerance_hz,
                                float minimum_dbfs, float minimum_purity) {
   unsigned window, half;
   double step;
   if (!d || !tone_window_plan(rate, center_hz, tolerance_hz, minimum_dbfs, minimum_purity, &window, &half, &step)) {
      return false;
   }
   d->rate = rate;
   d->window = window;
   d->hop = window / 2;
   d->bins = 2 * half + 1;
   d->center_hz = center_hz;
   d->tolerance_hz = tolerance_hz;
   d->minimum_dbfs = minimum_dbfs;
   d->minimum_purity = minimum_purity;
   d->bin_step = step;
   d->weight_sum = 0.;
   for (unsigned i = 0; i < window; i++) {
      d->weights[i] = (float)(.5 - .5 * cos(6.283185307179586 * i / (window - 1)));
      d->weight_sum += d->weights[i];
   }
   for (unsigned k = 0; k < d->bins; k++) {
      const double hz = center_hz + ((int)k - (int)half) * step;
      d->coefficients[k] = 2. * cos(6.283185307179586 * hz / rate);
   }
   rr_audio_tone_detector_reset(d);
   return true;
}
static void tone_analyze(rr_audio_tone_detector_t *d) {
   double power[129], energy = 0.;
   float weighted[RR_AUDIO_TONE_WINDOW_MAX];
   unsigned best = 0;
   for (unsigned i = 0, at = d->cursor; i < d->window; i++) {
      const double x = d->samples[at];
      weighted[i] = (float)(x * d->weights[i]);
      energy += x * x * d->weights[i];
      if (++at == d->window) {
         at = 0;
      }
   }
   for (unsigned k = 0; k < d->bins; k++) {
      double s1 = 0., s2 = 0.;
      const double coeff = d->coefficients[k];
      for (unsigned i = 0; i < d->window; i++) {
         const double s0 = weighted[i] + coeff * s1 - s2;
         s2 = s1;
         s1 = s0;
      }
      power[k] = fmax(0., s1*s1 + s2*s2 - coeff*s1*s2);
      if (power[k] > power[best]) {
         best = k;
      }
   }
   d->valid = true;
   d->detected = false;
   d->detected_hz = d->purity = 0.f;
   d->level_dbfs = -120.f;
   if (!best || best + 1 == d->bins || energy <= 1e-20) {
      return;
   }
   const double a = log(fmax(power[best-1], 1e-30));
   const double b = log(fmax(power[best], 1e-30));
   const double c = log(fmax(power[best+1], 1e-30));
   const double denom = a - 2.*b + c;
   const double delta = denom < -1e-12 ? fmax(-.5, fmin(.5, .5*(a-c)/denom)) : 0.;
   const double peak = exp(b - .25*(a-c)*delta);
   const double tone_power = 2.*peak/(d->weight_sum*d->weight_sum);
   d->detected_hz = (float)(d->center_hz + ((int)best - (int)(d->bins/2) + delta)*d->bin_step);
   d->level_dbfs = (float)(10.*log10(fmax(tone_power, 1e-12)));
   d->purity = (float)fmin(1., tone_power/(energy/d->weight_sum));
   d->detected = fabsf(d->detected_hz - d->center_hz) <= d->tolerance_hz &&
                 d->level_dbfs >= d->minimum_dbfs && d->purity >= d->minimum_purity;
}
bool rr_audio_tone_detector_process(rr_audio_tone_detector_t *d, const float *mono, size_t frames) {
   if (!d || !d->window || d->window > RR_AUDIO_TONE_WINDOW_MAX || !mono) {
      rr_audio_tone_detector_reset(d);
      return false;
   }
   for (size_t i = 0; i < frames; i++) {
      if (!isfinite(mono[i])) {
         rr_audio_tone_detector_reset(d);
         continue;
      }
      d->samples[d->cursor] = mono[i];
      if (++d->cursor == d->window) {
         d->cursor = 0;
      }
      if (d->filled < d->window) {
         if (++d->filled == d->window) {
            tone_analyze(d);
            d->since_analysis = 0;
         }
      } else if (++d->since_analysis >= d->hop) {
         tone_analyze(d);
         d->since_analysis = 0;
      }
   }
   return d->valid && d->detected;
}

void rr_audio_filter_reset(rr_audio_filter_t *f) {
   if (f) {
      for (unsigned ch=0;ch<RR_AUDIO_FILTER_MAX_CHANNELS;ch++) {
         f->z1[ch]=f->z2[ch]=0.;
         for(unsigned k=0;k<RR_AUDIO_FILTER_MAX_STAGES-1u;k++) {
            f->extra[k].z1[ch]=f->extra[k].z2[ch]=0.;
         }
      }
   }
}
static void filter_section_coeff(rr_audio_filter_kind_t kind,double w,double q,
   double *b0,double *b1,double *b2,double *a1,double *a2) {
   const double co=cos(w),alpha=sin(w)/(2.*q),a0=1.+alpha;
   switch(kind) {
      case RR_AUDIO_FILTER_LOW_PASS:
         *b0=*b2=(1.-co)*.5/a0;
         *b1=(1.-co)/a0;
         break;
      case RR_AUDIO_FILTER_HIGH_PASS:
         *b0=*b2=(1.+co)*.5/a0;
         *b1=-(1.+co)/a0;
         break;
      default:
         *b0=alpha/a0;
         *b1=0.;
         *b2=-alpha/a0;
         break;
   }
   *a1=-2.*co/a0;
   *a2=(1.-alpha)/a0;
}
bool rr_audio_filter_set_stages(rr_audio_filter_t *f,rr_audio_filter_kind_t kind,
   unsigned rate,unsigned channels,double hz,double q,unsigned stages) {
   if(!f || (unsigned)kind>RR_AUDIO_FILTER_HIGH_PASS || rate<8000 || rate>192000 ||
      !channels || channels>RR_AUDIO_FILTER_MAX_CHANNELS || !isfinite(hz) ||
      hz<10. || hz>.475*rate || !isfinite(q) || q<.1 || q>30. ||
      !stages || stages>RR_AUDIO_FILTER_MAX_STAGES) return false;
   if(f->rate==rate && f->channels==channels && f->kind==kind &&
      f->frequency_hz==hz && f->q==q && f->stages==stages) return true;
   if(f->rate!=rate || f->channels!=channels || f->kind!=kind || f->stages!=stages)
      rr_audio_filter_reset(f);
   const double pi=3.14159265358979323846,w=2.*pi*hz/rate;
   for(unsigned k=0;k<stages;k++) {
      double section_q=q;
      if(stages>1) {
         section_q=kind==RR_AUDIO_FILTER_BAND_PASS?
            q*sqrt(exp2(1./stages)-1.):
            q/(sqrt(2.)*cos((2.*k+1.)*pi/(4.*stages)));
      }
      if(!k) filter_section_coeff(kind,w,section_q,&f->b0,&f->b1,&f->b2,&f->a1,&f->a2);
      else {
         rr_audio_filter_section_t *section=&f->extra[k-1];
         filter_section_coeff(kind,w,section_q,&section->b0,&section->b1,&section->b2,&section->a1,&section->a2);
      }
   }
   f->kind=kind;
   f->rate=rate;
   f->channels=channels;
   f->frequency_hz=hz;
   f->q=q;
   f->stages=stages;
   return true;
}
bool rr_audio_filter_set(rr_audio_filter_t *f,rr_audio_filter_kind_t kind,
   unsigned rate,unsigned channels,double hz,double q) {
   return rr_audio_filter_set_stages(f,kind,rate,channels,hz,q,1);
}
static bool filter_section_sample(double x,double b0,double b1,double b2,double a1,double a2,
   double *z1,double *z2,double *output) {
   const double y=b0*x+*z1,next1=b1*x-a1*y+*z2,next2=b2*x-a2*y;
   if(!isfinite(x) || !isfinite(y) || fabs(y)>1e20 || !isfinite(next1) || !isfinite(next2)) return false;
   *z1=fabs(next1)<1e-30?0.:next1;
   *z2=fabs(next2)<1e-30?0.:next2;
   *output=y;
   return true;
}
bool rr_audio_filter_process_attenuated(rr_audio_filter_t *f, const float *in, float *out, size_t frames, double attenuation_db) {
   if (!f || !out || !f->rate || !f->channels || f->channels > RR_AUDIO_FILTER_MAX_CHANNELS ||
       frames > SIZE_MAX / sizeof(float) / f->channels || !isfinite(attenuation_db) ||
       attenuation_db < 0. || attenuation_db > 120. || !f->stages || f->stages>RR_AUDIO_FILTER_MAX_STAGES) {
      return false;
   }
   if (!in) {
      rr_audio_filter_reset(f);
      for (size_t i = 0; i < frames * f->channels; i++) {
         out[i] = 0.f;
      }
      return false;
   }
   const double dry = attenuation_db >= 120. ? 0. : pow(10., -attenuation_db / 20.);
   for (size_t i = 0; i < frames; i++) {
      for (unsigned ch = 0; ch < f->channels; ch++) {
         size_t at = i * f->channels + ch;
         const double x = in[at];
         double y=0.;
         bool ok=filter_section_sample(x,f->b0,f->b1,f->b2,f->a1,f->a2,&f->z1[ch],&f->z2[ch],&y);
         for(unsigned k=1;ok && k<f->stages;k++) {
            rr_audio_filter_section_t *section=&f->extra[k-1];
            ok=filter_section_sample(y,section->b0,section->b1,section->b2,section->a1,section->a2,
               &section->z1[ch],&section->z2[ch],&y);
         }
         if(!ok) {
            f->z1[ch]=f->z2[ch]=0.;
            for(unsigned k=1;k<f->stages;k++) {
               f->extra[k-1].z1[ch]=f->extra[k-1].z2[ch]=0.;
            }
            out[at]=0.f;
         } else {
            out[at]=(float)(dry*x+(1.-dry)*y);
         }
      }
   }
   return true;
}


bool rr_audio_filter_process(rr_audio_filter_t *f, const float *in, float *out, size_t frames) {
   return rr_audio_filter_process_attenuated(f,in,out,frames,120.);
}
