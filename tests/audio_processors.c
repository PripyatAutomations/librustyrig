// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/audio.processors.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void gate_test(void) {
   rr_audio_gate_t g;
   rr_audio_gate_init(&g, 16000, 1);
   rr_audio_gate_set(&g, -30.f, -36.f, 1.f, 20.f, 5.f);
   float in[320], out[320];
   for (unsigned i = 0; i < 320; i++) {
      in[i] = .25f;
   }
   for (unsigned n = 0; n < 6; n++) {
      rr_audio_gate_process(&g, in, out, 320, -1.f);
   }
   assert(g.open && g.gain > .95f && out[319] > .20f);
   for (unsigned i = 0; i < 320; i++) {
      in[i] = 0.f;
   }
   for (unsigned n = 0; n < 20; n++) {
      rr_audio_gate_process(&g, in, out, 320, -1.f);
   }
   assert(!g.open && g.gain < .01f);
   rr_audio_squelch_set(&g, .6f, .4f);
   for (unsigned i = 0; i < 320; i++) {
      in[i] = .25f;
   }
   for (unsigned n = 0; n < 6; n++) {
      rr_audio_gate_process(&g, in, out, 320, .9f);
   }
   assert(g.open && g.gain > .95f);
   for (unsigned n = 0; n < 20; n++) {
      rr_audio_gate_process(&g, in, out, 320, 0.f);
   }
   assert(!g.open);
}
/* Speech Detector COS is a boolean decision, not the raw speech score.
 * The squelch must open for COS=1 and remain closed for COS=0 even if
 * the audio itself is loud enough to defeat an ordinary noise gate. */
static void squelch_cos_test(void) {
   rr_audio_inline_gate_t sq;
   rr_audio_inline_gate_init(&sq, 16000, 1, 1234u);
   rr_audio_squelch_set(&sq.gate, .6f, .4f);
   float input[320], output[320];
   for (unsigned i = 0; i < 320; i++) {
      input[i] = .3f;
   }
   for (unsigned frame = 0; frame < 30; frame++) {
      rr_audio_inline_gate_process(&sq, input, output, 320, 0.f);
   }
   assert(!sq.gate.open && sq.gate.gain < .01f);
   for (unsigned frame = 0; frame < 10; frame++) {
      rr_audio_inline_gate_process(&sq, input, output, 320, 1.f);
   }
   assert(sq.gate.open && sq.gate.gain > .95f && output[319] > .25f);
   /* Allow the 150ms COS hang and 100ms exponential release to settle. */
   for (unsigned frame = 0; frame < 45; frame++) {
      rr_audio_inline_gate_process(&sq, input, output, 320, 0.f);
   }
   assert(!sq.gate.open && sq.gate.gain < .01f);
}
static void switch_test(void) {
   rr_audio_switch_t s;
   rr_audio_switch_init(&s, 48000, 2);
   rr_audio_switch_set(&s, .65f, .35f, 1.f);
   float a[960], b[960], out[960];
   for (unsigned i = 0; i < 960; i++) {
      a[i] = .1f;
      b[i] = -.5f;
   }
   rr_audio_switch_process(&s, a, b, out, 480, 1.f);
   assert(s.select_b && s.blend > .99f);
   assert(out[958] < -.49f);
   rr_audio_switch_process(&s, a, b, out, 480, .5f);
   assert(s.select_b); /* hysteresis */
   rr_audio_switch_process(&s, a, b, out, 480, 0.f);
   assert(!s.select_b && s.blend < .01f);
   assert(out[958] > .09f);
}
static void speech_test(void) {
   rr_speech_detector_t vad;
   rr_speech_detector_init(&vad, 16000);
   float silence[320] = {0};
   for (unsigned n = 0; n < 30; n++) {
      rr_speech_detector_process(&vad, silence, 320);
   }
   assert(rr_speech_level(vad.score) == RR_SPEECH_NONE);
   assert(rr_speech_level(.1f) == RR_SPEECH_NONE);
   assert(rr_speech_level(.3f) == RR_SPEECH_MAYBE);
   assert(rr_speech_level(.6f) == RR_SPEECH_PROBABLY);
   assert(rr_speech_level(.7f) == RR_SPEECH_YES);
   assert(rr_speech_level(.9f) == RR_SPEECH_DEFINITELY);
   assert(rr_speech_level(.55f) == RR_SPEECH_PROBABLY);
   assert(rr_speech_level(.84f) == RR_SPEECH_YES);
   assert(rr_speech_level(.85f) == RR_SPEECH_DEFINITELY);
   assert(rr_speech_level_name(RR_SPEECH_YES)[0] == 'S');
   float voice_like[320];
   for (unsigned i = 0; i < 320; i++) {
      voice_like[i] = .35f * sinf(2.f * 3.14159265358979323846f * 180.f * i / 16000.f);
   }
   for (unsigned n = 0; n < 30; n++) {
      rr_speech_detector_process(&vad, voice_like, 320);
   }
   assert(vad.score > .2f);
   /* Typical received AM voice may have a very modest audio RMS; it must
    * register without turning quiet broadband receiver hiss into speech. */
   rr_speech_detector_init(&vad, 16000);
   for (unsigned n = 0; n < 30; n++) {
      for (unsigned i = 0; i < 320; i++) {
         voice_like[i] = .0045f * sinf(2.f * 3.14159265358979323846f * 180.f * (i + 320u * n) / 16000.f);
      }
      rr_speech_detector_process(&vad, voice_like, 320);
   }
   assert(rr_speech_level(vad.score) >= RR_SPEECH_MAYBE);
   rr_speech_detector_init(&vad, 16000);
   uint32_t seed = 0x12345678u;
   for (unsigned n = 0; n < 30; n++) {
      for (unsigned i = 0; i < 320; i++) {
         seed ^= seed << 13;
         seed ^= seed >> 17;
         seed ^= seed << 5;
         voice_like[i] = .04f * ((float)(seed & 65535u) / 32768.f - 1.f);
      }
      rr_speech_detector_process(&vad, voice_like, 320);
   }
   assert(rr_speech_level(vad.score) == RR_SPEECH_NONE);
}
static void comfort_test(void) {
   rr_comfort_noise_t a, b;
   rr_comfort_noise_init(&a, 16000, 1, 0x10203040u);
   rr_comfort_noise_init(&b, 16000, 1, 0x50607080u);
   rr_comfort_noise_set(&a, -45.f, 5.f);
   rr_comfort_noise_set(&b, -45.f, 5.f);
   float x[320], y[320];
   rr_comfort_noise_process(&a, x, 320, true);
   rr_comfort_noise_process(&b, y, 320, true);
   double power = 0.;
   bool different = false;
   for (size_t i = 0; i < 320; i++) {
      assert(isfinite(x[i]) && fabsf(x[i]) < .03f);
      power += (double)x[i] * x[i];
      if (fabsf(x[i] - y[i]) > 1e-8f) {
         different = true;
      }
   }
   assert(different && power > 1e-9);
   rr_comfort_noise_process(&a, x, 320, false);
   float halfway = a.gain;
   assert(halfway > 0.f && halfway < 1.f);
   for (unsigned n = 0; n < 20; n++) {
      rr_comfort_noise_process(&a, x, 320, false);
   }
   assert(a.gain < .001f);

   rr_audio_gate_t gate;
   rr_audio_gate_init(&gate, 16000, 1);
   float speech[320];
   for (size_t i = 0; i < 320; i++) {
      speech[i] = .2f;
   }
   gate.open = true;
   rr_audio_squelch_comfort(&a, &gate, speech, 320, true);
   for (size_t i = 0; i < 320; i++) {
      assert(fabsf(speech[i] - .2f) < 1e-6f);
   }
   gate.open = false;
   for (size_t i = 0; i < 320; i++) {
      speech[i] = 0.f;
   }
   rr_audio_squelch_comfort(&a, &gate, speech, 320, true);
   double bed = 0.;
   for (size_t i = 0; i < 320; i++) {
      bed += speech[i] * speech[i];
   }
   assert(bed > 1e-10);
}
static void inline_gate_test(void) {
   rr_audio_inline_gate_t block;
   rr_audio_inline_gate_init(&block, 16000, 1, 0x39afe120u);
   rr_audio_squelch_set(&block.gate, .60f, .40f);
   rr_audio_gate_set(&block.gate, block.gate.threshold_open_db, block.gate.threshold_close_db, 1.f, 15.f, 10.f);
   rr_comfort_noise_set(&block.noise, -42.f, 10.f);
   block.comfort_enabled = true;
   float in[320], out[320];
   for (size_t i = 0; i < 320; i++) {
      in[i] = .24f;
   }
   for (unsigned k = 0; k < 10; k++) {
      rr_audio_inline_gate_process(&block, in, out, 320, .95f);
   }
   assert(block.gate.open && block.gate.gain > .999f);
   assert(block.noise.gain < .001f);
   assert(fabsf(out[319] - .24f) < .001f);
   /* Closed squelch produces an audible bed instead of hard silence. */
   for (size_t i = 0; i < 320; i++) {
      in[i] = 0.f;
   }
   for (unsigned k = 0; k < 20; k++) {
      rr_audio_inline_gate_process(&block, in, out, 320, 0.f);
   }
   assert(!block.gate.open && block.gate.gain < .001f);
   assert(block.noise.gain > .99f);
   double power = 0.;
   for (size_t i = 0; i < 320; i++) {
      power += out[i] * out[i];
   }
   assert(power > 1e-10);
   /* Reopening smoothly fades the noise away and restores speech PCM. */
   for (size_t i = 0; i < 320; i++) {
      in[i] = .24f;
   }
   for (unsigned k = 0; k < 10; k++) {
      rr_audio_inline_gate_process(&block, in, out, 320, .95f);
   }
   assert(block.gate.open && block.gate.gain > .999f);
   assert(block.noise.gain < .001f);
   assert(fabsf(out[319] - .24f) < .001f);
   /* Regression: an open gate must never mix the remaining CNG fade tail
    * into valid PCM, even immediately after a long closed interval. */
   for (unsigned k = 0; k < 20; k++) {
      for (size_t i = 0; i < 320; i++) in[i] = 0.f;
      rr_audio_inline_gate_process(&block, in, out, 320, 0.f);
   }
   assert(block.noise.gain > .99f);
   rr_audio_inline_gate_t reference = block;
   reference.comfort_enabled = false;
   for (size_t i = 0; i < 320; i++) in[i] = .24f;
   float clean[320];
   rr_audio_inline_gate_process(&block, in, out, 320, .95f);
   rr_audio_inline_gate_process(&reference, in, clean, 320, .95f);
   assert(block.gate.open && block.noise.gain > .01f);
   for (size_t i = 0; i < 320; i++)
      assert(fabsf(out[i] - clean[i]) < 1e-7f);
   /* Explicit disable returns to a fully silent closed squelch. */
   block.comfort_enabled = false;
   for (size_t i = 0; i < 320; i++) {
      in[i] = 0.f;
   }
   for (unsigned k = 0; k < 20; k++) {
      rr_audio_inline_gate_process(&block, in, out, 320, 0.f);
   }
   assert(block.noise.gain < .001f);
   assert(fabsf(out[319]) < .0001f);
   /* In-place processing is supported, including stereo channels. */
   rr_audio_inline_gate_init(&block, 48000, 2, 0x9a62d4f1u);
   float stereo[960];
   for (size_t i = 0; i < 480; i++) {
      stereo[2 * i] = .3f;
      stereo[2 * i + 1] = -.3f;
   }
   for (unsigned k = 0; k < 10; k++) {
      for (size_t i = 0; i < 480; i++) {
         stereo[2 * i] = .3f;
         stereo[2 * i + 1] = -.3f;
      }
      rr_audio_inline_gate_process(&block, stereo, stereo, 480, -1.f);
   }
   assert(block.gate.open);
   assert(stereo[958] > .29f && stereo[959] < -.29f);
}
static void adaptive_comfort_test(void) {
   rr_audio_inline_gate_t quiet, loud;
   rr_audio_inline_gate_init(&quiet, 16000, 1, 0xabc12345u);
   rr_audio_inline_gate_init(&loud, 16000, 1, 0xabc12345u);
   rr_audio_squelch_set(&quiet.gate, .6f, .4f);
   rr_audio_squelch_set(&loud.gate, .6f, .4f);
   quiet.comfort_enabled = true;
   loud.comfort_enabled = true;
   rr_audio_inline_gate_set_adaptive(&quiet, true, 15.f);
   rr_audio_inline_gate_set_adaptive(&loud, true, 15.f);
   float low[320], high[320], out_low[320], out_high[320];
   for (size_t i = 0; i < 320; i++) {
      low[i] = .02f;
      high[i] = .16f;
   }
   for (unsigned n = 0; n < 30; n++) {
      rr_audio_inline_gate_process(&quiet, low, out_low, 320, .95f);
      rr_audio_inline_gate_process(&loud, high, out_high, 320, .95f);
   }
   assert(quiet.recent_valid && loud.recent_valid);
   assert(rr_audio_inline_gate_recent_db(&loud) > rr_audio_inline_gate_recent_db(&quiet) + 17.f);
   const float held_low = quiet.recent_power;
   const float held_high = loud.recent_power;
   for (size_t i = 0; i < 320; i++) {
      low[i] = 0.f;
      high[i] = 0.f;
   }
   for (unsigned n = 0; n < 35; n++) {
      rr_audio_inline_gate_process(&quiet, low, out_low, 320, 0.f);
      rr_audio_inline_gate_process(&loud, high, out_high, 320, 0.f);
   }
   assert(!quiet.gate.open && !loud.gate.open);
   assert(fabsf(quiet.recent_power - held_low) < 1e-7f);
   assert(fabsf(loud.recent_power - held_high) < 1e-7f);
   double power_low = 0., power_high = 0.;
   for (size_t i = 0; i < 320; i++) {
      power_low += (double)out_low[i] * out_low[i];
      power_high += (double)out_high[i] * out_high[i];
   }
   assert(power_low > 1e-11);
   assert(power_high > power_low * 10.);
   /* Aggregate power spans 320 samples; compare mean-square level, not sum. */
   assert(power_high / 320. < .02);
   rr_audio_inline_gate_set_adaptive(&quiet, false, 15.f);
   assert(!quiet.comfort_adaptive);
}
static void shared_stereo_comfort_test(void) {
   rr_comfort_noise_t source;
   rr_comfort_noise_init(&source, 16000, 2, 0x12345678u);
   rr_comfort_noise_set(&source, -45.f, 5.f);
   float out[640];
   rr_comfort_noise_process(&source, out, 320, true);
   for (size_t i = 0; i < 320; i++) {
      assert(out[2 * i] == out[2 * i + 1]);
   }

   rr_audio_inline_gate_t block;
   rr_audio_inline_gate_init(&block, 16000, 2, 0xaabbccdd);
   rr_audio_gate_set(&block.gate, -36.f, -42.f, 5.f, 30.f, 20.f);
   rr_audio_inline_gate_set_adaptive(&block, false, 15.f);
   block.comfort_enabled = true;
   float input[640] = {0};
   for (unsigned n = 0; n < 30; n++) {
      rr_audio_inline_gate_process(&block, input, out, 320, -1.f);
   }
   assert(block.noise.gain > .9f);
   for (size_t i = 0; i < 320; i++) {
      assert(out[2 * i] == out[2 * i + 1]);
   }
   for (size_t i = 0; i < 640; i++) {
      input[i] = .2f;
   }
   /* The 80ms comfort envelope needs over four time constants after
    * speech opens before its gain is below 1%. */
   for (unsigned n = 0; n < 30; n++) {
      rr_audio_inline_gate_process(&block, input, out, 320, -1.f);
   }
   assert(block.gate.open);
   assert(block.noise.gain < .01f);
   assert(fabsf(out[638] - .2f) < .005f);
}
static void limiter_test(void) {
   rr_audio_limiter_t limiter;
   rr_audio_limiter_init(&limiter, 48000, 2);
   rr_audio_limiter_set(&limiter, RR_AUDIO_LIMITER, -6.f, 100.f);
   float in[960], out[960];
   for (size_t i = 0; i < 480; i++) {
      in[2 * i] = 1.5f;
      in[2 * i + 1] = -.75f;
   }
   rr_audio_limiter_process(&limiter, in, out, 480);
   const float ceiling = powf(10.f, -6.f / 20.f);
   for (size_t i = 0; i < 960; i++) {
      assert(isfinite(out[i]) && fabsf(out[i]) <= ceiling + 1e-6f);
   }
   assert(out[958] > 0.f && out[959] < 0.f);
   assert(fabsf(out[958] / out[959] + 2.f) < .01f);
   for (size_t i = 0; i < 960; i++) {
      in[i] = .05f;
   }
   float previous = limiter.gain;
   rr_audio_limiter_process(&limiter, in, out, 480);
   assert(limiter.gain > previous && limiter.gain <= 1.f);
   rr_audio_limiter_set(&limiter, RR_AUDIO_CLIP_HARD, -6.f, 0.f);
   for (size_t i = 0; i < 960; i++) {
      in[i] = (i & 1) ? -2.f : 2.f;
   }
   rr_audio_limiter_process(&limiter, in, out, 480);
   assert(fabsf(out[0] - ceiling) < 1e-5f);
   assert(fabsf(out[1] + ceiling) < 1e-5f);
   rr_audio_limiter_set(&limiter, RR_AUDIO_CLIP_SOFT, -6.f, 0.f);
   rr_audio_limiter_process(&limiter, in, out, 480);
   assert(out[0] > 0.f && out[0] < ceiling);
   assert(out[1] < 0.f && out[1] > -ceiling);
   rr_audio_limiter_process(&limiter, in, in, 480);
   assert(isfinite(in[0]) && in[0] < ceiling);
}
/* Persistent CW carriers should be suppressed without turning broad-spectrum
 * speech into silence. The control pin's 0 dB value is an exact bypass. */
static void autonotch_test(void) {
   rr_audio_autonotch_t notch;
   rr_audio_autonotch_init(&notch);
   assert(RR_AUDIO_AUTONOTCH_TRACKS == 6);
   assert(notch.max_cw == 4 && notch.max_carriers == 2);
   assert(notch.sensitivity == 5.f);
   /* Sensitivity changes the minimum evidence duration without changing
    * the per-mode notch quota or the output gain. A 240ms clean tone is
    * acquired at 10 but is still below the slow 0 setting's threshold. */
   {
      rr_audio_autonotch_t sensitive, conservative;
      rr_audio_autonotch_init(&sensitive);
      rr_audio_autonotch_init(&conservative);
      sensitive.sensitivity=10.f;
      conservative.sensitivity=0.f;
      float tone[320], wet[320], dry[320];
      for(unsigned frame=0;frame<12;frame++) {
         for(unsigned i=0;i<320;i++) {
            const double t=(double)(frame*320+i)/16000.;
            tone[i]=.2f*sinf((float)(6.283185307179586*1000.*t));
         }
         rr_audio_autonotch_process(&sensitive,tone,wet,320,60.f);
         rr_audio_autonotch_process(&conservative,tone,dry,320,60.f);
      }
      assert(sensitive.active_count>0);
      assert(conservative.active_count==0);
   }
   /* A nuisance carrier above the old 1700 Hz ceiling must be acquired. */
   {
      float high_in[320], high_out[320];
      for (unsigned frame = 0; frame < 40; frame++) {
         for (unsigned i = 0; i < 320; i++) {
            const float t = (float)(frame * 320 + i) / 16000.f;
            high_in[i] = .2f * sinf(6.2831853f * 2500.f * t);
         }
         rr_audio_autonotch_process(&notch, high_in, high_out, 320, 35.f);
      }
      assert(notch.active_count > 0);
      rr_audio_autonotch_init(&notch);
   }
   /* Override the 45s default only for this short expiry regression. */
   notch.carrier_tail_ms=4000.f;
   float in[320], out[320];
   double before = 0., after = 0.;
   for (unsigned frame = 0; frame < 70; frame++) {
      for (unsigned i = 0; i < 320; i++) {
         double t = (double)(frame * 320 + i) / 16000.;
         in[i] = .2f * sinf((float)(6.283185307179586 * 1000. * t));
      }
      rr_audio_autonotch_process(&notch, in, out, 320, 30.f);
      if (frame >= 60) {
         for (unsigned i = 0; i < 320; i++) {
            before += in[i] * in[i];
            after += out[i] * out[i];
         }
      }
   }
   assert(notch.frequency_hz >= 950.f && notch.frequency_hz <= 1050.f);
   assert(notch.hold_frames != 0);
   assert(after < before * .01); /* at least 20 dB actual suppression */
   /* A 4-second lock bridges pauses between separate beep bursts. */
   assert(notch.hold_ms == 8000.f);
   /* Keep the old finite-tail check short; the default steady-carrier
    * hold is deliberately 45 seconds for HF nuisance carriers. */
   for (unsigned i = 0; i < 320; i++) in[i] = 0.f;
   for (unsigned frame = 0; frame < 100; frame++)
      rr_audio_autonotch_process(&notch, in, out, 320, 30.f);
   assert(notch.hold_frames > 0 && notch.blend > .5f);
   for (unsigned frame = 0; frame < 120; frame++)
      rr_audio_autonotch_process(&notch, in, out, 320, 30.f);
   assert(notch.hold_frames == 0 && notch.blend < .5f);
   for (unsigned i = 0; i < 320; i++) {
      in[i] = (float)(.2 * sin(6.283185307179586 * 1000. * i / 16000.));
   }
   rr_audio_autonotch_process(&notch, in, out, 320, 0.f);
   for (unsigned i = 0; i < 320; i++) assert(fabsf(out[i] - in[i]) < 1e-5f);
   /* Notch center must interpolate an off-bin tone. A simple 50Hz-bin
    * notch would miss 975Hz badly even at a nominal 40dB setting. */
   rr_audio_autonotch_init(&notch);
   before = after = 0.;
   for (unsigned frame = 0; frame < 70; frame++) {
      for (unsigned i = 0; i < 320; i++) {
         const double t = (double)(frame * 320 + i) / 16000.;
         in[i] = .2f * sinf((float)(6.283185307179586 * 975. * t));
      }
      rr_audio_autonotch_process(&notch, in, out, 320, 40.f);
      if (frame >= 60) {
         for (unsigned i = 0; i < 320; i++) {
            before += in[i] * in[i];
            after += out[i] * out[i];
         }
      }
   }
   assert(notch.frequency_hz > 955.f && notch.frequency_hz < 995.f);
   assert(after < before * .015);
   /* A CW oscillator that wanders +/-15 Hz must stay suppressed after
    * acquisition, without ducking a separate weak audio component.
    * A static Q=45 notch with no center tracking loses this moving tone. */
   rr_audio_autonotch_init(&notch);
   double phase=0., tone_in=0., tone_out=0., useful_in=0., useful_out=0.;
   for (unsigned frame=0;frame<160;frame++) {
      float tone_reference[320], useful_reference[320];
      for (unsigned i=0;i<320;i++) {
         const double t=(double)(frame*320+i)/16000.;
         const double hz=975. + 15.*sin(6.283185307179586*.7*t);
         phase+=6.283185307179586*hz/16000.;
         tone_reference[i]=(float)sin(phase);
         useful_reference[i]=(float)sin(6.283185307179586*430.*t);
         in[i]=.12f*tone_reference[i]+.018f*useful_reference[i];
      }
      rr_audio_autonotch_process(&notch,in,out,320,40.f);
      if(frame>=120) for(unsigned i=0;i<320;i++) {
         tone_in+=in[i]*tone_reference[i];
         tone_out+=out[i]*tone_reference[i];
         useful_in+=in[i]*useful_reference[i];
         useful_out+=out[i]*useful_reference[i];
      }
   }
   assert(notch.hold_frames>0);
   assert(tone_in>0. && fabs(tone_out/tone_in)<.35);
   assert(useful_in>0. && useful_out/useful_in>.85 &&
          useful_out/useful_in<1.15);
   /* A strong 1000Hz interference tone must not suppress an unrelated
    * 400Hz signal. Compare coherent amplitudes after the detector settles. */
   rr_audio_autonotch_init(&notch);
   double keep_in = 0., keep_out = 0., reject_in = 0., reject_out = 0.;
   for (unsigned frame = 0; frame < 80; frame++) {
      for (unsigned i = 0; i < 320; i++) {
         const double t = (double)(frame * 320 + i) / 16000.;
         in[i] = .20f * sinf((float)(6.283185307179586 * 1000. * t)) +
                 .02f * sinf((float)(6.283185307179586 * 400. * t));
      }
      rr_audio_autonotch_process(&notch, in, out, 320, 30.f);
      if (frame >= 70) {
         for (unsigned i = 0; i < 320; i++) {
            const double t = (double)(frame * 320 + i) / 16000.;
            const double keep = sin(6.283185307179586 * 400. * t);
            const double reject = sin(6.283185307179586 * 1000. * t);
            keep_in += in[i] * keep;
            keep_out += out[i] * keep;
            reject_in += in[i] * reject;
            reject_out += out[i] * reject;
         }
      }
   }
   assert(keep_in > 0. && reject_in > 0.);
   assert(keep_out / keep_in > .90 && keep_out / keep_in < 1.10);
   assert(fabs(reject_out / reject_in) < .12);
   /* Quiet CW below the old 0.20 Goertzel power floor, mixed with
    * broadband noise. This must acquire/hold without volume ducking. */
   rr_audio_autonotch_init(&notch);
   unsigned noise_rng = 0xabc34729u;
   before = after = 0.;
   double voice_in = 0., voice_out = 0.;
   for (unsigned frame = 0; frame < 90; frame++) {
      for (unsigned i = 0; i < 320; i++) {
         const double t = (double)(frame * 320 + i) / 16000.;
         noise_rng = noise_rng * 1664525u + 1013904223u;
         const float noise = .003f * (float)((int)((noise_rng >> 16) & 65535) - 32768) / 32768.f;
         const float voice = .004f * sinf((float)(6.283185307179586 * 430. * t));
         in[i] = .004f * sinf((float)(6.283185307179586 * 1000. * t)) + voice + noise;
      }
      rr_audio_autonotch_process(&notch, in, out, 320, 35.f);
      if (frame >= 80) {
         for (unsigned i = 0; i < 320; i++) {
            const double t = (double)(frame * 320 + i) / 16000.;
            const double tone = sin(6.283185307179586 * 1000. * t);
            const double voice = sin(6.283185307179586 * 430. * t);
            before += in[i] * tone;
            after += out[i] * tone;
            voice_in += in[i] * voice;
            voice_out += out[i] * voice;
         }
      }
   }
   assert(notch.hold_frames && notch.blend > .5f);
   /* A multi-notch bank may display another active frequency in its
    * legacy status field; require a real 1 kHz notch in the track table. */
   bool found_quiet_tone=false;
   for(unsigned t=0;t<RR_AUDIO_AUTONOTCH_TRACKS;t++) {
      if(notch.tracks[t].hz>975.f && notch.tracks[t].hz<1025.f &&
         notch.tracks[t].hold_frames && notch.tracks[t].blend>.5f)
         found_quiet_tone=true;
   }
   assert(found_quiet_tone);
   assert(before > 0. && fabs(after / before) < .25);
   /* A second synthetic carrier (430 Hz) may land between 50 Hz
    * analysis bins: the narrow Q=45 notch must still suppress the primary
    * 1000 Hz interferer without muting the full mixed audio. */
   assert(voice_in > 0. && fabs(voice_out / voice_in) < 1.10);
   /* Continuous heterodyne with speech masking: the steady detector
    * must acquire without a single CW off/on transition. */
   rr_audio_autonotch_init(&notch);
   before=after=0.;
   for (unsigned frame=0; frame<90; frame++) {
      for (unsigned i=0; i<320; i++) {
         double t=(double)(frame*320+i)/16000.;
         float speech=(frame%11<2) ? .015f*sinf((float)(6.283185307179586*540.*t)) : 0.f;
         in[i]=.045f*sinf((float)(6.283185307179586*1050.*t))+speech;
      }
      rr_audio_autonotch_process(&notch,in,out,320,35.f);
      if (frame>=80) for (unsigned i=0;i<320;i++) {
         double t=(double)(frame*320+i)/16000.;
         double carrier=sin(6.283185307179586*1050.*t);
         before+=in[i]*carrier;
         after+=out[i]*carrier;
      }
   }
   assert(notch.frequency_hz>1025.f && notch.frequency_hz<1075.f);
   assert(notch.hold_frames>0 && notch.blend>.5f);
   assert(before>0. && fabs(after/before)<.22);
   /* A held historical CW notch and a newly acquired CW lock 6 Hz away
    * represent one whistle. Do not burn two filter slots for this carrier,
    * and verify that the post-filter signal really loses tone energy. */
   rr_audio_autonotch_init(&notch);
   for(unsigned frame=0;frame<50;frame++) {
      for(unsigned i=0;i<320;i++) {
         const double t=(double)(frame*320+i)/16000.;
         in[i]=.17f*sinf((float)(6.283185307179586*910.*t));
      }
      rr_audio_autonotch_process(&notch,in,out,320,60.f);
   }
   unsigned original=RR_AUDIO_AUTONOTCH_TRACKS;
   for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++)
      if (notch.tracks[i].hold_frames) {
         original=i;
         break;
      }
   assert(original<RR_AUDIO_AUTONOTCH_TRACKS);
   unsigned duplicate=(original+1)%RR_AUDIO_AUTONOTCH_TRACKS;
   notch.tracks[duplicate]=notch.tracks[original];
   notch.tracks[duplicate].hz=notch.tracks[original].hz+6.f;
   notch.tracks[duplicate].mode=1;
   notch.tracks[duplicate].peak_power*=.5f;
   for(unsigned frame=0;frame<20;frame++) {
      for(unsigned i=0;i<320;i++) {
         const double t=(double)((frame+50)*320+i)/16000.;
         in[i]=.17f*sinf((float)(6.283185307179586*910.*t));
      }
      rr_audio_autonotch_process(&notch,in,out,320,60.f);
   }
   unsigned overlapping=0;
   for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++)
      if(notch.tracks[i].hold_frames &&
         fabsf(notch.tracks[i].hz-910.f)<20.f) overlapping++;
   assert(overlapping==1);
   /* A displayed tracking lock is not sufficient: verify actual PCM. */
   before=after=0.;
   for(unsigned frame=0;frame<10;frame++) {
      for(unsigned i=0;i<320;i++) {
         const double t=(double)((frame+70)*320+i)/16000.;
         in[i]=.17f*sinf((float)(6.283185307179586*910.*t));
      }
      rr_audio_autonotch_process(&notch,in,out,320,60.f);
      for(unsigned i=0;i<320;i++) {before+=in[i]*in[i];after+=out[i]*out[i];}
   }
   assert(before>0. && after<before*.03);
   /* Per-mode maxima must limit active filters without changing the
    * global four-slot cap. Zero CW quota must not block carrier mode. */
   rr_audio_autonotch_init(&notch);
   notch.max_cw=0;
   notch.max_carriers=1;
   for(unsigned frame=0;frame<45;frame++) {
      for(unsigned i=0;i<320;i++) {
         const double t=(double)(frame*320+i)/16000.;
         in[i]=.20f*sinf((float)(6.283185307179586*600.*t))+
               .20f*sinf((float)(6.283185307179586*1200.*t));
      }
      rr_audio_autonotch_process(&notch,in,out,320,30.f);
   }
   unsigned held_carriers=0,held_cw=0;
   for(unsigned j=0;j<RR_AUDIO_AUTONOTCH_TRACKS;j++) {
      if(notch.tracks[j].hold_frames) {
         if(notch.tracks[j].mode==2) held_carriers++;
         if(notch.tracks[j].mode==1) held_cw++;
      }
   }
   assert(held_carriers==1 && held_cw==0);
   /* A keyed nuisance is intermittent: two brief 1000Hz bursts (each
    * under the 400ms steady-carrier fallback) establish a cadence lock.
    * Broadband receive noise remains present throughout the off gap. */
   rr_audio_autonotch_init(&notch);
   noise_rng = 0x925f7193u;
   for (unsigned frame = 0; frame < 27; frame++) {
      const bool keyed = (frame >= 2 && frame < 8) || (frame >= 16 && frame < 22);
      for (unsigned i = 0; i < 320; i++) {
         const double t = (double)(frame * 320 + i) / 16000.;
         noise_rng = noise_rng * 1664525u + 1013904223u;
         const float hiss = .003f * (float)((int)((noise_rng >> 16) & 65535) - 32768) / 32768.f;
         in[i] = hiss + (keyed ? .025f * sinf((float)(6.283185307179586 * 1000. * t)) : 0.f);
      }
      rr_audio_autonotch_process(&notch, in, out, 320, 35.f);
      if (frame == 10) assert(notch.hold_frames == 0);
      if (frame == 23) {
         assert(notch.cadence_bursts >= 2);
         assert(notch.hold_frames > 0 && notch.blend > .5f);
         assert(fabsf(notch.frequency_hz - 1000.f) < 25.f);
      }
   }
   /* Different-pitch short bursts are not a recurring CW cadence. */
   rr_audio_autonotch_init(&notch);
   for (unsigned frame = 0; frame < 27; frame++) {
      const float pitch = frame >= 16 && frame < 22 ? 1200.f : 1000.f;
      const bool keyed = (frame >= 2 && frame < 8) || (frame >= 16 && frame < 22);
      for (unsigned i = 0; i < 320; i++) {
         const double t = (double)(frame * 320 + i) / 16000.;
         in[i] = keyed ? .025f * sinf((float)(6.283185307179586 * pitch * t)) : 0.f;
      }
      rr_audio_autonotch_process(&notch, in, out, 320, 35.f);
   }
   assert(notch.hold_frames == 0);
   /* Starting without a sustained carrier must not damage useful audio. */
   rr_audio_autonotch_init(&notch);
   for (unsigned frame = 0; frame < 15; frame++) {
      for (unsigned i = 0; i < 320; i++) {
         float t = (float)(frame * 320 + i) / 16000.f;
         in[i] = .10f * sinf(6.2831853f * 450.f * t) +
                 .10f * sinf(6.2831853f * 920.f * t) +
                 .10f * sinf(6.2831853f * 1700.f * t);
      }
      rr_audio_autonotch_process(&notch, in, out, 320, 60.f);
   }
   assert(notch.frequency_hz == 0.f || notch.hold_frames == 0);
   for (unsigned i = 0; i < 320; i++) assert(fabsf(out[i] - in[i]) < 1e-5f);
}

/* A corrupt IIR history must not latch the entire downstream voice path
 * into silence.  The next broadband PCM frame must be forwarded. */
/* At 120 the detector removes only its narrow tone. A separate audio
 * frequency must survive; disabling detection restores the original PCM. */
/* HQ uses the same 20 ms spectral cadence and 50 Hz bins as LQ.
 * Exercise irregular frame sizes, native 44.1/48 kHz IIR coefficients,
 * off-bin acquisition and non-target speech preservation. */
static void autonotch_native_hq_test(void) {
   for (unsigned index=0; index<2; index++) {
      const unsigned rate=index ? 48000u : 44100u;
      const unsigned window=rate/50u;
      rr_audio_autonotch_t n;
      assert(rr_audio_autonotch_init_rate(&n,rate));
      assert(n.sample_rate==rate && n.window_size==window);
      float input[960],output[960];
      double rejected_before=0.,rejected_after=0.;
      double retained_before=0.,retained_after=0.;
      unsigned long long cursor=0;
      /* 90 windows = 1.8 seconds, delivered in irregular chunks. */
      for(unsigned w=0;w<90;w++) {
         unsigned done=0;
         while(done<window) {
            unsigned count=73u+(w%7u)*29u;
            if(count>window-done)count=window-done;
            for(unsigned i=0;i<count;i++) {
               const double t=(double)(cursor+i)/rate;
               input[i]=.22f*sinf((float)(6.283185307179586*975.*t))+
                        .018f*sinf((float)(6.283185307179586*430.*t));
            }
            rr_audio_autonotch_process(&n,input,output,count,60.f);
            if(w>=75)for(unsigned i=0;i<count;i++) {
               const double t=(double)(cursor+i)/rate;
               const double target=sin(6.283185307179586*975.*t);
               const double speech=sin(6.283185307179586*430.*t);
               rejected_before+=input[i]*target;
               rejected_after+=output[i]*target;
               retained_before+=input[i]*speech;
               retained_after+=output[i]*speech;
               assert(isfinite(output[i]));
            }
            cursor+=count;
            done+=count;
         }
      }
      assert(n.active_count && fabsf(n.frequency_hz-975.f)<30.f);
      assert(rejected_before>0. && fabs(rejected_after/rejected_before)<.3);
      assert(retained_before>0. && retained_after/retained_before>.75 &&
             retained_after/retained_before<1.25);
      /* The 20ms clock is independent of the chunk boundary. */
      assert(n.window_count==0);
   }
   rr_audio_autonotch_t invalid;
   assert(!rr_audio_autonotch_init_rate(&invalid,22050));
}
static void autonotch_hard_cut_test(void) {
   rr_audio_autonotch_t notch;
   rr_audio_autonotch_init(&notch);
   float input[320], output[320];
   bool locked=false;
   for(unsigned window=0;window<130;window++) {
      for(unsigned i=0;i<320;i++)
         input[i]=.45f*sinf(2.f*3.14159265358979323846f*
                            1000.f*(float)(window*320u+i)/16000.f);
      rr_audio_autonotch_process(&notch,input,output,320,120.f);
      if(notch.active_count) locked=true;
   }
   assert(locked);
   /* The strong 1000-Hz tone should remain attenuated but a 3000-Hz
    * voice component must never be hard-muted. */
   for(unsigned i=0;i<320;i++) {
      float phase=(float)i/16000.f;
      input[i]=.4f*sinf(2.f*3.14159265358979323846f*1000.f*phase)
              +.2f*sinf(2.f*3.14159265358979323846f*3000.f*phase);
   }
   rr_audio_autonotch_process(&notch,input,output,320,120.f);
   double retained=0.;
   for(unsigned i=0;i<320;i++)
      retained+=output[i]*sinf(2.f*3.14159265358979323846f*
                               3000.f*(float)i/16000.f);
   assert(fabs(retained)>10.); /* non-target audio is passed through */
   notch.cw_enabled=false;
   notch.carrier_enabled=false;
   for(unsigned i=0;i<320;i++)
      input[i]=.2f*sinf(2.f*3.14159265358979323846f*1000.f*i/16000.f);
   rr_audio_autonotch_process(&notch,input,output,320,120.f);
   bool passed=false;
   for(unsigned i=0;i<320;i++)
      if(fabsf(output[i])>.00001f) passed=true;
   assert(passed);
}
static void autonotch_corrupt_state_failopen_test(void) {
   rr_audio_autonotch_t notch;
   rr_audio_autonotch_init(&notch);
   float input[320], output[320];
   for (unsigned i=0; i<320; i++)
      input[i]=.15f*sinf(6.2831853f*720.f*(float)i/16000.f);
   rr_audio_notch_track_t *t=&notch.tracks[0];
   t->hz=1000.f;
   t->mode=2;
   t->hold_frames=16000;
   t->blend=1.f;
   t->b0=1.f;t->b1=-1.f;t->b2=1.f;
   t->a1=-1.f;t->a2=.9f;
   t->z1=INFINITY;
   rr_audio_autonotch_process(&notch,input,output,320,60.f);
   for(unsigned i=0;i<320;i++) {
      assert(isfinite(output[i]));
      assert(fabsf(output[i]-input[i])<1e-5f);
   }
   assert(t->hold_frames==0 && t->blend==0.f);
}
static void tone_detector_test(void) {
   static rr_audio_tone_detector_t d;
   float pcm[960];
   for (unsigned rate_index = 0; rate_index < 3; rate_index++) {
      const unsigned rate = (unsigned[]){16000, 44100, 48000}[rate_index];
      assert(rr_audio_tone_detector_set(&d, rate, 2600.f, 50.f, -40.f, .65f));
      for (unsigned tone = 0; tone < 5; tone++) {
         const double hz = (double[]){2600., 2560., 2640., 2680., 2300.}[tone];
         rr_audio_tone_detector_reset(&d);
         for (unsigned block = 0; block < 12; block++) {
            for (unsigned i = 0; i < rate/50; i++) {
               pcm[i] = .2f * sinf((float)(6.283185307179586 * hz * (block*(rate/50)+i)/rate));
            }
            rr_audio_tone_detector_process(&d, pcm, rate/50);
         }
         assert(d.valid && d.detected == (tone < 3));
         if (tone < 3) {
            assert(fabs(d.detected_hz - hz) < 4.);
         }
      }
      memset(pcm, 0, sizeof(pcm));
      for (unsigned block = 0; block < 8; block++) {
         rr_audio_tone_detector_process(&d, pcm, rate/50);
      }
      assert(d.valid && !d.detected);
      rr_audio_tone_detector_reset(&d);
      assert(!d.valid && !d.detected);
   }
   assert(!rr_audio_tone_detector_set(&d, 16000, 7900.f, 500.f, -40.f, .65f));
}
static double filter_response(rr_audio_filter_kind_t kind, unsigned rate, double frequency) {
   rr_audio_filter_t f = {0};
   assert(rr_audio_filter_set(&f, kind, rate, 2, 1000., .7071067811865476));
   double energy = 0.;
   float pcm[2 * 320];
   for (unsigned block = 0; block < 100; block++) {
      for (unsigned i = 0; i < 320; i++) {
         pcm[2*i] = (float)sin(6.283185307179586 * frequency * (block * 320 + i) / rate);
         pcm[2*i+1] = 0.f;
      }
      assert(rr_audio_filter_process(&f, pcm, pcm, 320));
      for (unsigned i = 0; i < 320; i++) {
         assert(pcm[2*i+1] == 0.f);
         if (block >= 50) {
            energy += pcm[2*i] * pcm[2*i];
         }
      }
   }
   assert(!rr_audio_filter_set(&f, kind, rate, 2, rate / 2., .707));
   assert(f.frequency_hz == 1000.);
   rr_audio_filter_reset(&f);
   assert(f.z1[0] == 0. && f.z2[0] == 0.);
   return sqrt(2. * energy / 16000.);
}
static void test_native_filters(void) {
   const unsigned rates[] = {16000, 44100, 48000};
   for (unsigned i = 0; i < sizeof(rates)/sizeof(rates[0]); i++) {
      unsigned rate = rates[i];
      assert(filter_response(RR_AUDIO_FILTER_LOW_PASS, rate, 100.) > .95);
      assert(filter_response(RR_AUDIO_FILTER_LOW_PASS, rate, 5000.) < .06);
      assert(filter_response(RR_AUDIO_FILTER_HIGH_PASS, rate, 100.) < .02);
      assert(filter_response(RR_AUDIO_FILTER_HIGH_PASS, rate, 5000.) > .95);
      assert(filter_response(RR_AUDIO_FILTER_BAND_PASS, rate, 1000.) > .98);
      assert(filter_response(RR_AUDIO_FILTER_BAND_PASS, rate, 100.) < .16);
      assert(filter_response(RR_AUDIO_FILTER_BAND_PASS, rate, 5000.) < .3);
   }
}
int main(void) {
   test_native_filters();
   tone_detector_test();
   gate_test();
   squelch_cos_test();
   switch_test();
   speech_test();
   comfort_test();
   inline_gate_test();
   adaptive_comfort_test();
   shared_stereo_comfort_test();
   limiter_test();
   autonotch_test();
   autonotch_native_hq_test();
   autonotch_hard_cut_test();
   autonotch_corrupt_state_failopen_test();
   puts("PASS: audio gate, squelch, A/B switch, speech and adaptive CW notch");
   return 0;
}
