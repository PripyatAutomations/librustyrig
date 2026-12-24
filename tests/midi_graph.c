// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/midi.graph.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>

static void event(rr_midi_voice_t *v, uint8_t status, uint8_t number,
                  uint8_t value) {
   rr_midi_event_t e;
   assert(rr_midi_decode_short("mock:keys", status, number, value, &e));
   assert(rr_midi_voice_event(v, &e));
}

int main(void) {
   rr_midi_voice_t v;
   assert(rr_midi_voice_init(&v, "mock:keys", 0, 12, 2.));
   rr_midi_event_t e;
   assert(rr_midi_decode_short("mock:keys", 0x90, 60, 127, &e));
   assert(!rr_midi_voice_event(&v, &e));
   rr_midi_voice_present(&v, true);
   event(&v, 0x90, 60, 127);
   assert(v.out.pitch == 4. && v.out.gate == 10. && v.out.velocity == 10.);
   event(&v, 0x90, 72, 64);
   assert(v.out.pitch == 5. && v.out.note == 72);
   event(&v, 0x80, 72, 0);
   assert(v.out.note == 60 && v.out.gate == 10.);
   event(&v, 0xe0, 127, 127);
   assert(fabs(v.out.pitch - (4. + 2./12.)) < 1e-10 && v.out.bend == 10.);
   event(&v, 0xb0, 64, 127);
   event(&v, 0x90, 60, 0);
   assert(v.out.gate == 10.);
   event(&v, 0xb0, 64, 0);
   assert(v.out.gate == 0. && v.out.velocity == 0.);
   event(&v, 0xb0, 121, 0);
   assert(v.out.bend == 5.);
   event(&v, 0x90, 60, 80);
   event(&v, 0x90, 60, 90);
   assert(v.count == 1);
   event(&v, 0xb0, 1, 127);
   event(&v, 0xd0, 127, 0);
   assert(v.out.modulation == 10. && v.out.pressure == 10.);
   assert(rr_midi_decode_short("mock:keys", 0x91, 72, 127, &e));
   assert(!rr_midi_voice_event(&v, &e));
   assert(rr_midi_decode_short("mock:other", 0x90, 72, 127, &e));
   assert(!rr_midi_voice_event(&v, &e));
   rr_midi_voice_present(&v, false);
   assert(v.out.gate == 0. && v.out.modulation == 0. && v.count == 0);
   assert(!rr_midi_voice_event(&v, &e));
   rr_midi_voice_present(&v, true);
   for (unsigned n = 0; n < 128; n++) {
      event(&v, 0x90, (uint8_t)n, 127);
   }
   assert(v.count == 128 && v.out.note == 127);
   event(&v, 0x90, 0, 127);
   assert(v.count == 128 && v.out.pitch == 0.);
   event(&v, 0xb0, 123, 0);
   assert(v.count == 0 && v.out.gate == 0.);

   rr_midi_binding_t b = {
      .source = "midi.desk.ch1.cc007", .target = "proc.knob.1",
      .minimum = 2., .maximum = 8.
   };
   double value = -1.;
   assert(rr_midi_binding_value(&b, b.source, true, 5., false, &value));
   assert(value == 5.);
   assert(!rr_midi_binding_value(&b, "other", true, 10., true, &value));
   assert(!rr_midi_binding_value(&b, b.source, false, 0., false, &value));
   assert(value == 5.);
   assert(!rr_midi_binding_value(&b, b.source, true, NAN, false, &value));
   b.minimum = 10.;
   b.maximum = 0.;
   assert(rr_midi_binding_value(&b, b.source, true, 10., true, &value));
   assert(value == 0.);
   b.gate = true;
   assert(rr_midi_binding_value(&b, b.source, true, 0., true, &value));
   assert(value == 0.);
   assert(rr_midi_binding_value(&b, b.source, false, 10., true, &value));
   assert(value == 10.);
   rr_midi_cc_state_t state = {0};
   assert(!rr_midi_cc_apply(&state, RR_MIDI_CC_PICKUP, 0, false, 0, 100, 1, 50, &value));
   assert(rr_midi_cc_apply(&state, RR_MIDI_CC_PICKUP, 70, false, 0, 100, 1, 50, &value));
   assert(value == 55.);
   assert(!rr_midi_cc_apply(&state, RR_MIDI_CC_PICKUP, 71, false, 0, 100, 1, 5, &value));
   assert(rr_midi_cc_apply(&state, RR_MIDI_CC_TWOS_COMPLEMENT, 127, false, 0, 100, 2, 50, &value));
   assert(value == 48.);
   assert(rr_midi_cc_apply(&state, RR_MIDI_CC_BINARY_OFFSET, 65, false, 0, 100, 2, 50, &value));
   assert(value == 52.);
   assert(rr_midi_cc_apply(&state, RR_MIDI_CC_SIGN_MAGNITUDE, 65, false, 0, 100, 2, 50, &value));
   assert(value == 48.);
   char alias[25];
   unsigned channel, cc;
   assert(rr_midi_cc_source_parse("midi.desk.ch16.cc127", alias, &channel, &cc));
   assert(channel == 15 && cc == 127);
   assert(!rr_midi_cc_source_parse("midi.desk.ch01.cc127", alias, &channel, &cc));
   assert(!rr_midi_cc_source_parse("midi.desk.ch1.cc128", alias, &channel, &cc));
   rr_midi_kind_t kind;
   assert(rr_midi_source_parse("midi.pads.ch2.note036", alias, &channel, &kind, &cc));
   assert(kind == RR_MIDI_NOTE_ON && channel == 1 && cc == 36);
   assert(!rr_midi_cc_source_parse("midi.pads.ch2.note036", alias, &channel, &cc));
   assert(rr_midi_source_parse("midi.keys.ch1.bend000", alias, &channel, &kind, &cc));
   assert(kind == RR_MIDI_PITCH_BEND);
   assert(!rr_midi_source_parse("midi.keys.ch1.bend001", NULL, NULL, NULL, NULL));
   assert(rr_midi_decode_short("mock:keys", 0x80, 36, 0, &e));
   assert(rr_midi_source_matches(RR_MIDI_NOTE_ON, 36, &e));
   assert(!rr_midi_source_matches(RR_MIDI_NOTE_ON, 37, &e));
   bool down = false, high = false;
   assert(rr_midi_button_apply(&down, true, true, false, &high) && high);
   assert(!rr_midi_button_apply(&down, true, true, true, &high));
   assert(!rr_midi_button_apply(&down, true, false, true, &high));
   assert(rr_midi_button_apply(&down, true, true, true, &high) && !high);
   assert(rr_midi_button_apply(&down, false, false, true, &high) && !high);
   rr_midi_cc_state_t fine = {0};
   assert(rr_midi_cc_apply_range(&fine, RR_MIDI_CC_ABSOLUTE, 8193, 16383,
      false, 0., 16383., 1., 0., &value));
   assert(value == 8193.);
   assert(!rr_midi_cc_apply_range(&fine, RR_MIDI_CC_TWOS_COMPLEMENT, 8193, 16383,
      false, 0., 16383., 1., 0., &value));
   puts("PASS: MIDI note-to-CV and explicit control binding");
   return 0;
}
