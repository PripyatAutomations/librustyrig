// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_MIDI_H
#define LIBRUSTYRIG_MIDI_H
/* Versioned, host- and platform-neutral MIDI 1.0 input ABI.
 * rrclient and rrserver consume exactly the same normalized events.
 * Native backends live in optional shared modules (ALSA, CoreMIDI, WinMM).
 * Callbacks run on backend threads: marshal to the host's control reactor,
 * never mutate the graph, key PTT, or enter a real-time PCM thread here. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define RR_MIDI_ABI 1u
#define RR_MIDI_DEVICE_ID_MAX 96
#define RR_MIDI_DEVICE_NAME_MAX 128

typedef enum {
   RR_MIDI_NOTE_OFF = 1,
   RR_MIDI_NOTE_ON,
   RR_MIDI_CC,
   RR_MIDI_POLY_PRESSURE,
   RR_MIDI_CHANNEL_PRESSURE,
   RR_MIDI_PITCH_BEND,
   RR_MIDI_PROGRAM_CHANGE
} rr_midi_kind_t;

typedef struct {
   char id[RR_MIDI_DEVICE_ID_MAX]; /* backend-prefixed identity, not an index */
   char name[RR_MIDI_DEVICE_NAME_MAX];
} rr_midi_device_t;

typedef struct {
   rr_midi_kind_t kind;
   uint8_t channel; /* zero-based 0..15 */
   uint8_t number;  /* note, controller or program (unused for pitch bend) */
   uint16_t value;  /* 0..127, or 0..16383 for pitch bend */
   char device[RR_MIDI_DEVICE_ID_MAX];
} rr_midi_event_t;

typedef void (*rr_midi_event_fn)(const rr_midi_event_t *, void *);
typedef void (*rr_midi_present_fn)(const char *device, bool present, void *);

/* Pure MIDI 1.0 decoding/normalization; no operating-system dependency.
 * Note-On velocity zero becomes Note-Off. SysEx/system messages ignored. */
bool rr_midi_decode_short(const char *device, uint8_t status, uint8_t data1,
                          uint8_t data2, rr_midi_event_t *out);
double rr_midi_voltage(const rr_midi_event_t *event); /* unipolar 0..10V */
bool rr_midi_gate(const rr_midi_event_t *event); /* 0/10V gate */
bool rr_midi_source_id(const rr_midi_event_t *event, char *out, size_t size);
/* A user-selected alias ("desk", "keys") is a stable graph block ID even
 * when ALSA/WinMM transient device indices change on reconnect. */
bool rr_midi_source_id_named(const rr_midi_event_t *event,
                             const char *alias, char *out, size_t size);
/* Serialized byte stream, including running status and realtime bytes. */
typedef struct {
   uint8_t status, data1, have;
   bool sysex;
} rr_midi_stream_t;
size_t rr_midi_feed(rr_midi_stream_t *stream, const char *device,
                    const uint8_t *bytes, size_t length,
                    rr_midi_event_fn callback, void *user);

/* Host-agnostic control adapter. Every event creates/updates a named CV
 * source (0..10 V), with a Boolean gate derived from the SAME event.
 * Disconnect invalidates all that device's controls, including held notes
 * and buttons. Hosts attach only explicitly wired outputs to their graph.
 * The notify callback may run on a MIDI backend thread. */
typedef void (*rr_midi_control_fn)(const char *source, bool valid,
                                   double volts, bool gate, void *user);
typedef struct rr_midi_control_bank rr_midi_control_bank_t;
rr_midi_control_bank_t *rr_midi_control_bank_new(
   rr_midi_control_fn notify, void *user);
/* Bind a physical device to a stable user-facing graph name before
 * processing events. Reject duplicate aliases and active-device renames. */
bool rr_midi_control_bank_alias(rr_midi_control_bank_t *bank,
                                const char *device, const char *alias);
/* A disconnected source remains disarmed even if an OS MIDI callback
 * races the unplug notification. Re-arm only after present=true. */
void rr_midi_control_bank_connect(rr_midi_control_bank_t *bank,
                                  const char *device);
void rr_midi_control_bank_event(rr_midi_control_bank_t *bank,
                                const rr_midi_event_t *event);
void rr_midi_control_bank_disconnect(rr_midi_control_bank_t *bank,
                                     const char *device);
void rr_midi_control_bank_free(rr_midi_control_bank_t *bank);

/* Optional module: the host loads a backend with rr_midi_host_load().
 * API size/version permit future MIDI 2.0 or bidirectional extensions. */
typedef struct {
   uint32_t abi;
   uint32_t size;
   const char *platform;
   size_t (*enumerate)(rr_midi_device_t *out, size_t capacity);
   void *(*open_input)(const char *device, rr_midi_event_fn,
                       rr_midi_present_fn, void *user);
   void (*close_input)(void *);
} rr_midi_backend_t;
typedef const rr_midi_backend_t *(*rr_midi_backend_entry_fn)(void);
#define RR_MIDI_BACKEND_SYMBOL "rr_midi_backend_v1"

typedef struct rr_midi_host rr_midi_host_t;
rr_midi_host_t *rr_midi_host_load(const char *module_path,
                                 char *error, size_t error_size);
/* Resolve the installed optional platform module; no shell commands,
 * host-specific application code or SSH configuration required. */
rr_midi_host_t *rr_midi_host_load_installed(char *error, size_t error_size);
const char *rr_midi_host_platform(const rr_midi_host_t *);
size_t rr_midi_host_enumerate(rr_midi_host_t *, rr_midi_device_t *, size_t);
bool rr_midi_host_open_input(rr_midi_host_t *, const char *,
                             rr_midi_event_fn, rr_midi_present_fn, void *);
void rr_midi_host_close_input(rr_midi_host_t *);
void rr_midi_host_unload(rr_midi_host_t *);
#ifdef __cplusplus
}
#endif
#endif
