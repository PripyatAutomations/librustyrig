// SPDX-License-Identifier: GPL-2.0-only
/* Fake provider proves that neither GTK nor ALSA nor a radio is needed
 * for the portable loader and callback contract. */
#include <librustyrig/midi.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
   char id[RR_MIDI_DEVICE_ID_MAX];
   rr_midi_present_fn present;
   void *user;
} mock_input_t;
static size_t mock_list(rr_midi_device_t *out, size_t capacity) {
   if (out && capacity) {
      strcpy(out[0].id, "mock:surface");
      strcpy(out[0].name, "USB test fader");
   }
   return 1;
}
static void *mock_open(const char *id, rr_midi_event_fn callback,
                       rr_midi_present_fn present, void *user) {
   if (strcmp(id, "mock:surface")) {
      return NULL;
   }
   mock_input_t *input = calloc(1, sizeof(*input));
   if (!input) {
      return NULL;
   }
   strcpy(input->id, id);
   input->present = present;
   input->user = user;
   if (present) {
      present(id, true, user);
   }
   rr_midi_event_t event = {
      .kind = RR_MIDI_CC, .channel = 0, .number = 7, .value = 100
   };
   strcpy(event.device, id);
   callback(&event, user);
   return input;
}
static void mock_close(void *handle) {
   mock_input_t *in = handle;
   if (in && in->present) {
      in->present(in->id, false, in->user);
   }
   free(in);
}
const rr_midi_backend_t *rr_midi_backend_v1(void) {
   static const rr_midi_backend_t ops = {
      RR_MIDI_ABI, sizeof(rr_midi_backend_t),
      "mock", mock_list, mock_open, mock_close
   };
   return &ops;
}
