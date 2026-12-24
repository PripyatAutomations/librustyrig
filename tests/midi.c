// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/midi.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
typedef struct {
   int count, present, missing, control_updates, invalidated;
   char last_source[96];
   double last_volts;
   bool last_gate;
   rr_midi_event_t last;
} probe_t;
static void control_event(const char *source, bool valid,
                          double volts, bool gate, void *user) {
   probe_t *p = user;
   snprintf(p->last_source, sizeof(p->last_source), "%s", source);
   p->last_volts = volts;
   p->last_gate = gate;
   if (valid) p->control_updates++;
   else p->invalidated++;
}
static void received(const rr_midi_event_t *event, void *user) {
   probe_t *p = user;
   p->last = *event;
   p->count++;
}
static void presence(const char *device, bool online, void *user) {
   probe_t *p = user;
   assert(device && *device);
   if (online) p->present++;
   else p->missing++;
}
int main(int argc, char **argv) {
   rr_midi_event_t e;
   assert(rr_midi_decode_short("alsa:12:1", 0xb2, 74, 127, &e));
   assert(e.kind == RR_MIDI_CC && e.channel == 2 && e.number == 74);
   assert(rr_midi_voltage(&e) == 10. && rr_midi_gate(&e));
   char id[80], again[80];
   assert(rr_midi_source_id(&e, id, sizeof(id)));
   assert(rr_midi_source_id(&e, again, sizeof(again)));
   assert(!strcmp(id, again) && strstr(id, ".ch3.cc074"));
   assert(rr_midi_source_id_named(&e, "desk", again, sizeof(again)));
   assert(!strcmp(again, "midi.desk.ch3.cc074"));
   assert(!rr_midi_source_id_named(&e, "../oops", again, sizeof(again)));
   assert(rr_midi_decode_short("alsa:12:1", 0xb2, 74, 63, &e));
   assert(!rr_midi_gate(&e) && rr_midi_voltage(&e) < 5.);
   assert(rr_midi_decode_short("alsa:12:1", 0x90, 60, 0, &e));
   assert(e.kind == RR_MIDI_NOTE_OFF && rr_midi_voltage(&e) == 0.);
   assert(rr_midi_decode_short("alsa:12:1", 0x90, 60, 100, &e));
   assert(e.kind == RR_MIDI_NOTE_ON && e.value == 100 && rr_midi_gate(&e));
   assert(rr_midi_decode_short("alsa:12:1", 0xe0, 0, 64, &e));
   assert(e.kind == RR_MIDI_PITCH_BEND && e.value == 8192);
   assert(fabs(rr_midi_voltage(&e) - 5.) < 0.001);
   assert(rr_midi_decode_short("alsa:12:1", 0xe0, 127, 127, &e));
   assert(rr_midi_voltage(&e) == 10.);
   assert(rr_midi_decode_short("alsa:12:1", 0xc0, 4, 0, &e));
   assert(e.kind == RR_MIDI_PROGRAM_CHANGE && e.value == 4);
   assert(!rr_midi_decode_short("alsa:12:1", 0xb0, 1, 255, &e));
   assert(!rr_midi_decode_short("alsa:12:1", 0xf0, 0, 0, &e));

   rr_midi_stream_t stream = {0};
   probe_t p = {0};
   const uint8_t bytes[] = {
      0xb0, 7, 1, 8, 127, /* running status: two CCs */
      0xf8, 9, 64,       /* realtime preserves running status */
      0xf0, 1, 2, 0xf7,  /* ignore SysEx */
      0x90, 60, 85, 61, 0, /* note on, note off via velocity zero */
      0xc0, 7, 8,        /* program changes with running status */
      0xe0, 0, 64
   };
   assert(rr_midi_feed(&stream, "mock:surface", bytes,
                       sizeof(bytes), received, &p) == 8);
   assert(p.count == 8 && p.last.kind == RR_MIDI_PITCH_BEND);
   rr_midi_control_bank_t *bank = rr_midi_control_bank_new(control_event, &p);
   assert(bank);
   assert(rr_midi_control_bank_alias(bank, "mock:surface", "desk"));
   assert(!rr_midi_control_bank_alias(bank, "mock:other", "desk"));
   assert(!rr_midi_control_bank_alias(bank, "mock:other", "not/valid"));
   assert(rr_midi_decode_short("mock:surface", 0x90, 60, 127, &e));
   rr_midi_control_bank_event(bank, &e);
   assert(p.control_updates == 1 && p.last_gate &&
          p.last_volts == 10.);
   assert(!strcmp(p.last_source, "midi.desk.ch1.note060"));
   assert(!rr_midi_control_bank_alias(bank, "mock:surface", "changed"));
   assert(rr_midi_decode_short("mock:surface", 0xb0, 7, 127, &e));
   rr_midi_control_bank_event(bank, &e);
   assert(p.control_updates == 2);
   assert(rr_midi_decode_short("mock:other", 0xb0, 7, 100, &e));
   rr_midi_control_bank_event(bank, &e);
   assert(p.control_updates == 3);
   rr_midi_control_bank_disconnect(bank, "mock:surface");
   assert(p.invalidated == 2 && p.last_volts == 0. && !p.last_gate);
   assert(rr_midi_control_bank_alias(bank, "mock:surface", "desk"));
   /* An in-flight USB packet after port removal must never reassert a
    * held button until the device is explicitly reconnected. */
   rr_midi_control_bank_event(bank, &e); /* e belongs to mock:other here */
   assert(p.control_updates == 4);
   assert(rr_midi_decode_short("mock:surface", 0x90, 60, 127, &e));
   rr_midi_control_bank_event(bank, &e);
   assert(p.control_updates == 4);
   rr_midi_control_bank_connect(bank, "mock:surface");
   rr_midi_control_bank_event(bank, &e);
   assert(p.control_updates == 5 && p.last_gate);
   rr_midi_control_bank_disconnect(bank, "mock:surface");
   assert(p.invalidated == 3);
   rr_midi_control_bank_disconnect(bank, "mock:surface");
   assert(p.invalidated == 2); /* no duplicate invalidation */
   rr_midi_control_bank_disconnect(bank, "mock:other");
   assert(p.invalidated == 3);
   rr_midi_control_bank_free(bank);

   char error[256] = {0};
   assert(!rr_midi_host_load("/missing/rrmidi.so", error, sizeof(error)));
   assert(*error);
   assert(argc >= 2);
   rr_midi_host_t *host = rr_midi_host_load(argv[1], error, sizeof(error));
   if (!host) {
      fprintf(stderr, "MIDI module failed: %s\n", error);
      return 1;
   }
   assert(!strcmp(rr_midi_host_platform(host), "mock"));
   assert(rr_midi_host_enumerate(host, NULL, 0) == 1);
   rr_midi_device_t dev = {0};
   assert(rr_midi_host_enumerate(host, &dev, 1) == 1);
   assert(!strcmp(dev.id, "mock:surface"));
   assert(rr_midi_host_open_input(host, dev.id, received, presence, &p));
   assert(p.present == 1 && p.last.kind == RR_MIDI_CC);
   assert(p.last.value == 100);
   rr_midi_host_unload(host);
   assert(p.missing == 1);
   puts("PASS: portable MIDI decode, running status, CV, mock backend load/unload");
   return 0;
}
