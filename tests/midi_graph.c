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
   puts("PASS: MIDI note-to-CV and explicit control binding");
   return 0;
}
