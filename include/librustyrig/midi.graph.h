// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_MIDI_GRAPH_H
#define LIBRUSTYRIG_MIDI_GRAPH_H
#include <librustyrig/midi.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Reactor-owned state: one instance per placed Note to CV block.
 * Resolve the configured logical alias to a physical port in the host.
 * No backend callbacks, locks, allocations, GTK or implicit graph routes. */
typedef struct {
   double pitch, gate, velocity, bend, modulation, pressure;
   uint8_t note;
} rr_midi_cv_t;

typedef struct {
   char device[RR_MIDI_DEVICE_ID_MAX];
   uint8_t channel, zero_note;
   double bend_semitones;
   uint8_t order[128], velocity[128];
   bool held[128], sustain;
   unsigned count;
   uint16_t bend;
   rr_midi_cv_t out;
   bool online;
} rr_midi_voice_t;

/* Channel is zero-based. For example, zero_note=12 gives C0 = 0 V,
 * with one volt per octave, clipped to the graph's 0..10 V range.
 * bend_semitones is the positive/negative pitch bend range. */
bool rr_midi_voice_init(rr_midi_voice_t *, const char *device,
                        unsigned channel, unsigned zero_note,
                        double bend_semitones);
void rr_midi_voice_present(rr_midi_voice_t *, bool present);
/* True if an event was consumed by this voice. Read out after each
 * accepted event and publish the pins as one control-reactor update. */
bool rr_midi_voice_event(rr_midi_voice_t *, const rr_midi_event_t *);

/* Explicit source-to-widget binding. Source is the stable source ID from
 * rr_midi_source_id_named(); target is the host's stable control ID,
 * never a GTK object, label, or index. The host persists this record and
 * applies the result through the same parameter setter as manual edits.
 * Multiple bindings may consume a source, but one writer per target is
 * recommended. Continuous controls retain their last value on unplug;
 * gates release to the configured minimum. */
typedef struct {
   char source[96], target[128];
   double minimum, maximum;
   bool gate;
} rr_midi_binding_t;

bool rr_midi_binding_valid(const rr_midi_binding_t *);
bool rr_midi_binding_value(const rr_midi_binding_t *, const char *source,
                           bool valid, double volts, bool gate,
                           double *value);

/* Absolute CC, soft takeover and common relative encoder encodings.
 * State belongs to the binding, not the device or widget toolkit.
 * Reset it on remap/unplug. Current is the authoritative graph value.
 * In relative mode step is the change per detent. */
typedef enum {
   RR_MIDI_CC_ABSOLUTE = 0,
   RR_MIDI_CC_PICKUP,
   RR_MIDI_CC_TWOS_COMPLEMENT,
   RR_MIDI_CC_BINARY_OFFSET,
   RR_MIDI_CC_SIGN_MAGNITUDE
} rr_midi_cc_mode_t;
typedef struct {
   bool seen, latched;
   double previous, applied;
} rr_midi_cc_state_t;
bool rr_midi_cc_apply(rr_midi_cc_state_t *, rr_midi_cc_mode_t,
                      unsigned raw, bool invert, double minimum,
                      double maximum, double step, double current,
                      double *value);
/* Preserve native resolution for absolute sources (e.g. 14-bit bend).
 * Relative encodings are defined only for 7-bit CC. */
bool rr_midi_cc_apply_range(rr_midi_cc_state_t *, rr_midi_cc_mode_t,
                      unsigned raw, unsigned raw_max, bool invert,
                      double minimum, double maximum, double step,
                      double current, double *value);
/* Logical channel source. NOTE_ON represents both Note-On and Note-Off.
 * Bend, pressure and program use number zero. */
bool rr_midi_source_parse(const char *, char alias[25], unsigned *channel,
                          rr_midi_kind_t *kind, unsigned *number);
bool rr_midi_source_matches(rr_midi_kind_t, unsigned number,
                            const rr_midi_event_t *);
/* Button state is edge-sensitive for toggle mode. Follow mode reflects
 * the physical gate. On unplug reset state and publish an inactive gate. */
bool rr_midi_button_apply(bool *down, bool toggle, bool high,
                          bool current, bool *value);
/* Logical CC identifier, e.g. midi.desk.ch1.cc074. */
bool rr_midi_cc_source_parse(const char *, char alias[25],
                             unsigned *channel, unsigned *cc);
#ifdef __cplusplus
}
#endif
#endif
