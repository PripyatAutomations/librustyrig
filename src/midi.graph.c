// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/midi.graph.h>
#include <math.h>
#include <string.h>

static double clip(double value, double lo, double hi) {
   if (value < lo) {
      return lo;
   }
   if (value > hi) {
      return hi;
   }
   return value;
}

static void remove_note(rr_midi_voice_t *v, unsigned note) {
   for (unsigned i = 0; i < v->count; i++) {
      if (v->order[i] == note) {
         memmove(v->order + i, v->order + i + 1, v->count - i - 1);
         v->count--;
         break;
      }
   }
}

static void release_unheld(rr_midi_voice_t *v) {
   for (unsigned i = 0; i < 128; i++) {
      if (!v->held[i]) {
         remove_note(v, i);
      }
   }
}

static void clear_notes(rr_midi_voice_t *v) {
   memset(v->held, 0, sizeof(v->held));
   memset(v->velocity, 0, sizeof(v->velocity));
   v->count = 0;
}

static void publish(rr_midi_voice_t *v) {
   const double bend = ((double)v->bend - 8192.) /
      (v->bend >= 8192 ? 8191. : 8192.);
   v->out.bend = 5. + 5. * bend;
   if (!v->count || !v->online) {
      v->out.gate = 0.;
      v->out.velocity = 0.;
      return; /* retain last pitch so an envelope can release naturally */
   }
   const unsigned note = v->order[v->count - 1];
   v->out.note = (uint8_t)note;
   v->out.pitch = clip(((double)note - v->zero_note +
                        bend * v->bend_semitones) / 12., 0., 10.);
   v->out.gate = 10.;
   v->out.velocity = 10. * v->velocity[note] / 127.;
}

bool rr_midi_voice_init(rr_midi_voice_t *v, const char *device,
                        unsigned channel, unsigned zero_note,
                        double bend_semitones) {
   if (!v || !device || !*device || strlen(device) >= sizeof(v->device) ||
       channel >= 16 || zero_note > 127 || !isfinite(bend_semitones) ||
       bend_semitones < 0. || bend_semitones > 127.) {
      return false;
   }
   rr_midi_voice_t fresh = {0};
   memcpy(fresh.device, device, strlen(device) + 1);
   fresh.channel = (uint8_t)channel;
   fresh.zero_note = (uint8_t)zero_note;
   fresh.bend_semitones = bend_semitones;
   fresh.bend = 8192;
   fresh.out.bend = 5.;
   *v = fresh;
   return true;
}

void rr_midi_voice_present(rr_midi_voice_t *v, bool present) {
   if (!v || v->online == present) {
      return;
   }
   v->online = present;
   clear_notes(v);
   v->sustain = false;
   v->bend = 8192;
   v->out.modulation = 0.;
   v->out.pressure = 0.;
   publish(v);
}

bool rr_midi_voice_event(rr_midi_voice_t *v, const rr_midi_event_t *e) {
   if (!v || !e || !v->online || e->channel != v->channel ||
       !memchr(e->device, 0, sizeof(e->device)) ||
       strcmp(v->device, e->device) || e->number > 127 ||
       e->value > (e->kind == RR_MIDI_PITCH_BEND ? 16383 : 127)) {
      return false;
   }
   const unsigned note = e->number;
   switch (e->kind) {
      case RR_MIDI_NOTE_ON:
         if (e->value) {
            remove_note(v, note);
            v->held[note] = true;
            v->velocity[note] = (uint8_t)e->value;
            v->order[v->count++] = (uint8_t)note;
            break;
         }
         /* A directly supplied velocity-zero Note-On is a Note-Off. */
         /* fall through */
      case RR_MIDI_NOTE_OFF:
         v->held[note] = false;
         if (!v->sustain) {
            remove_note(v, note);
         }
         break;
      case RR_MIDI_PITCH_BEND:
         v->bend = e->value;
         break;
      case RR_MIDI_CHANNEL_PRESSURE:
         v->out.pressure = 10. * e->value / 127.;
         break;
      case RR_MIDI_CC:
         switch (e->number) {
            case 1:
               v->out.modulation = 10. * e->value / 127.;
               break;
            case 64:
               v->sustain = e->value >= 64;
               if (!v->sustain) {
                  release_unheld(v);
               }
               break;
            case 120: /* All Sound Off */
               clear_notes(v);
               break;
            case 121: /* Reset All Controllers */
               v->sustain = false;
               release_unheld(v);
               v->bend = 8192;
               v->out.modulation = 0.;
               v->out.pressure = 0.;
               break;
            case 123: /* All Notes Off respects sustain */
               memset(v->held, 0, sizeof(v->held));
               if (!v->sustain) {
                  clear_notes(v);
               }
               break;
            default:
               return false;
         }
         break;
      default:
         return false;
   }
   publish(v);
   return true;
}

bool rr_midi_binding_valid(const rr_midi_binding_t *b) {
   return b && b->source[0] && b->target[0] &&
      memchr(b->source, 0, sizeof(b->source)) &&
      memchr(b->target, 0, sizeof(b->target)) &&
      isfinite(b->minimum) && isfinite(b->maximum) &&
      isfinite(b->maximum - b->minimum);
}

bool rr_midi_binding_value(const rr_midi_binding_t *b, const char *source,
                           bool valid, double volts, bool gate,
                           double *value) {
   if (!rr_midi_binding_valid(b) || !source || !value ||
       strcmp(source, b->source) || (!valid && !b->gate)) {
      return false;
   }
   if (b->gate) {
      *value = valid && gate ? b->maximum : b->minimum;
      return true;
   }
   if (!isfinite(volts)) {
      return false;
   }
   const double fraction = clip(volts, 0., 10.) / 10.;
   *value = b->minimum + fraction * (b->maximum - b->minimum);
   return true;
}
