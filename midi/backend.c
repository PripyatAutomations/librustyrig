// SPDX-License-Identifier: GPL-2.0-only
/* Optional MIDI-1 input provider. Same public ABI on Linux, macOS, Win64.
 * No native MIDI SDK headers enter librustyrig/rrclient/rrserver core.
 * The host owns graph integration and marshals callback events to its
 * control-reactor thread. No backend issues PTT, CAT or audio commands. */
#include <librustyrig/midi.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
typedef struct {
   HMIDIIN handle;
   atomic_bool disconnected;
   char id[RR_MIDI_DEVICE_ID_MAX];
   rr_midi_event_fn event;
   rr_midi_present_fn present;
   void *user;
} midi_input_t;

static void CALLBACK midi_receive(HMIDIIN handle, UINT message,
                                  DWORD_PTR instance, DWORD_PTR param1,
                                  DWORD_PTR param2) {
   (void)handle;
   (void)param2;
   midi_input_t *input = (midi_input_t *)instance;
   if (message == MIM_CLOSE) {
      if (!atomic_exchange(&input->disconnected, true) && input->present) {
         input->present(input->id, false, input->user);
      }
      return;
   }
   if (!atomic_load(&input->disconnected) &&
       (message == MIM_DATA || message == MIM_MOREDATA)) {
      const DWORD value = (DWORD)param1;
      rr_midi_event_t e;
      if (rr_midi_decode_short(input->id, (uint8_t)value,
                               (uint8_t)(value >> 8u),
                               (uint8_t)(value >> 16u), &e)) {
         input->event(&e, input->user);
      }
   }
}

static size_t midi_enumerate(rr_midi_device_t *out, size_t capacity) {
   const UINT count = midiInGetNumDevs();
   size_t filled = 0;
   for (UINT i = 0; i < count; i++) {
      MIDIINCAPSA caps;
      if (midiInGetDevCapsA(i, &caps, sizeof(caps)) != MMSYSERR_NOERROR) {
         continue;
      }
      if (out && filled < capacity) {
         snprintf(out[filled].id, sizeof(out[filled].id), "winmm:%u", i);
         snprintf(out[filled].name, sizeof(out[filled].name),
                  "%s", caps.szPname);
      }
      filled++;
   }
   return filled;
}

static void *midi_open(const char *device, rr_midi_event_fn event,
                       rr_midi_present_fn present, void *user) {
   unsigned id;
   char junk;
   if (!device || sscanf(device, "winmm:%u%c", &id, &junk) != 1 ||
       id >= midiInGetNumDevs()) {
      return NULL;
   }
   midi_input_t *input = calloc(1, sizeof(*input));
   if (!input) {
      return NULL;
   }
   snprintf(input->id, sizeof(input->id), "%s", device);
   input->event = event;
   input->present = present;
   input->user = user;
   if (midiInOpen(&input->handle, id, (DWORD_PTR)midi_receive,
                  (DWORD_PTR)input, CALLBACK_FUNCTION) != MMSYSERR_NOERROR) {
      free(input);
      return NULL;
   }
   if (midiInStart(input->handle) != MMSYSERR_NOERROR) {
      midiInClose(input->handle);
      free(input);
      return NULL;
   }
   if (present) {
      present(input->id, true, user);
   }
   return input;
}
static void midi_close(void *opaque) {
   midi_input_t *input = opaque;
   if (!input) {
      return;
   }
   midiInStop(input->handle);
   midiInReset(input->handle);
   midiInClose(input->handle);
   if (!atomic_exchange(&input->disconnected, true) && input->present) {
      input->present(input->id, false, input->user);
   }
   free(input);
}
#define MIDI_PLATFORM "winmm"

#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>
typedef struct {
   MIDIClientRef client;
   MIDIPortRef port;
   MIDIEndpointRef source;
   char id[RR_MIDI_DEVICE_ID_MAX];
   rr_midi_stream_t stream;
   rr_midi_event_fn event;
   rr_midi_present_fn present;
   void *user;
   atomic_bool disconnected;
} midi_input_t;
static void midi_read(const MIDIPacketList *packets, void *opaque, void *source) {
   (void)source;
   midi_input_t *input = opaque;
   if (atomic_load(&input->disconnected)) {
      return;
   }
   const MIDIPacket *packet = &packets->packet[0];
   for (UInt32 i = 0; i < packets->numPackets; i++) {
      rr_midi_feed(&input->stream, input->id, packet->data,
                   packet->length, input->event, input->user);
      packet = MIDIPacketNext(packet);
   }
}
static void midi_notify(const MIDINotification *notification, void *opaque) {
   midi_input_t *input = opaque;
   if (notification->messageID != kMIDIMsgObjectRemoved ||
       atomic_load(&input->disconnected)) {
      return;
   }
   const MIDIObjectAddRemoveNotification *removed =
      (const MIDIObjectAddRemoveNotification *)notification;
   if (removed->child == input->source &&
       !atomic_exchange(&input->disconnected, true)) {
      if (input->present) {
         input->present(input->id, false, input->user);
      }
   }
}
static bool midi_unique_id(MIDIEndpointRef source, SInt32 *unique) {
   return MIDIObjectGetIntegerProperty(source, kMIDIPropertyUniqueID,
                                       unique) == noErr;
}
static size_t midi_enumerate(rr_midi_device_t *out, size_t capacity) {
   size_t filled = 0;
   for (ItemCount i = 0; i < MIDIGetNumberOfSources(); i++) {
      MIDIEndpointRef source = MIDIGetSource(i);
      SInt32 unique;
      if (!source || !midi_unique_id(source, &unique)) {
         continue;
      }
      if (out && filled < capacity) {
         snprintf(out[filled].id, sizeof(out[filled].id),
                  "coremidi:%ld", (long)unique);
         CFStringRef name = NULL;
         if (MIDIObjectGetStringProperty(
                source, kMIDIPropertyDisplayName, &name) == noErr && name) {
            if (!CFStringGetCString(name, out[filled].name,
                                    sizeof(out[filled].name),
                                    kCFStringEncodingUTF8)) {
               snprintf(out[filled].name, sizeof(out[filled].name),
                        "CoreMIDI source %ld", (long)unique);
            }
            CFRelease(name);
         } else {
            snprintf(out[filled].name, sizeof(out[filled].name),
                     "CoreMIDI source %ld", (long)unique);
         }
      }
      filled++;
   }
   return filled;
}
static void *midi_open(const char *device, rr_midi_event_fn event,
                       rr_midi_present_fn present, void *user) {
   long unique;
   char junk;
   if (!device || sscanf(device, "coremidi:%ld%c", &unique, &junk) != 1) {
      return NULL;
   }
   MIDIEndpointRef source = 0;
   for (ItemCount i = 0; i < MIDIGetNumberOfSources(); i++) {
      MIDIEndpointRef candidate = MIDIGetSource(i);
      SInt32 id;
      if (candidate && midi_unique_id(candidate, &id) && (long)id == unique) {
         source = candidate;
         break;
      }
   }
   if (!source) {
      return NULL;
   }
   midi_input_t *input = calloc(1, sizeof(*input));
   if (!input) {
      return NULL;
   }
   snprintf(input->id, sizeof(input->id), "%s", device);
   input->source = source;
   input->event = event;
   input->present = present;
   input->user = user;
   if (MIDIClientCreate(CFSTR("RustyRig MIDI"), midi_notify, input,
                        &input->client) != noErr ||
       MIDIInputPortCreate(input->client, CFSTR("RustyRig input"), midi_read,
                           input, &input->port) != noErr ||
       MIDIPortConnectSource(input->port, source, NULL) != noErr) {
      if (input->port) {
         MIDIPortDispose(input->port);
      }
      if (input->client) {
         MIDIClientDispose(input->client);
      }
      free(input);
      return NULL;
   }
   if (present) {
      present(input->id, true, user);
   }
   return input;
}
static void midi_close(void *opaque) {
   midi_input_t *input = opaque;
   if (!input) {
      return;
   }
   const bool was_disconnected = atomic_exchange(
      &input->disconnected, true);
   MIDIPortDisconnectSource(input->port, input->source);
   MIDIPortDispose(input->port);
   MIDIClientDispose(input->client);
   if (!was_disconnected && input->present) {
      input->present(input->id, false, input->user);
   }
   free(input);
}
#define MIDI_PLATFORM "coremidi"

#else
#include <alsa/asoundlib.h>
#include <glib.h>
#include <poll.h>
typedef struct {
   snd_seq_t *seq;
   int port;
   int source_client, source_port;
   char id[RR_MIDI_DEVICE_ID_MAX];
   GThread *thread;
   volatile gint running;
   rr_midi_event_fn event;
   rr_midi_present_fn present;
   void *user;
   bool disconnected;
} midi_input_t;
static size_t midi_enumerate(rr_midi_device_t *out, size_t capacity) {
   snd_seq_t *seq = NULL;
   if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_INPUT,
                    SND_SEQ_NONBLOCK) < 0) {
      return 0;
   }
   snd_seq_client_info_t *client;
   snd_seq_port_info_t *port;
   snd_seq_client_info_alloca(&client);
   snd_seq_port_info_alloca(&port);
   snd_seq_client_info_set_client(client, -1);
   size_t found = 0;
   while (snd_seq_query_next_client(seq, client) >= 0) {
      const int client_id = snd_seq_client_info_get_client(client);
      if (client_id == snd_seq_client_id(seq)) {
         continue;
      }
      snd_seq_port_info_set_client(port, client_id);
      snd_seq_port_info_set_port(port, -1);
      while (snd_seq_query_next_port(seq, port) >= 0) {
         const unsigned caps = snd_seq_port_info_get_capability(port);
         if ((caps & (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ)) !=
                     (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ)) {
            continue;
         }
         if (out && found < capacity) {
            snprintf(out[found].id, sizeof(out[found].id), "alsa:%d:%d",
                     client_id, snd_seq_port_info_get_port(port));
            snprintf(out[found].name, sizeof(out[found].name), "%s: %s",
                     snd_seq_client_info_get_name(client),
                     snd_seq_port_info_get_name(port));
         }
         found++;
      }
   }
   snd_seq_close(seq);
   return found;
}
static bool midi_port_exists(midi_input_t *in) {
   snd_seq_port_info_t *port;
   snd_seq_port_info_alloca(&port);
   return snd_seq_get_any_port_info(in->seq, in->source_client,
                                   in->source_port, port) >= 0;
}
static void midi_translate(midi_input_t *in, const snd_seq_event_t *raw) {
   uint8_t status, first, second;
   switch (raw->type) {
      case SND_SEQ_EVENT_NOTEON:
         status = 0x90u | (raw->data.note.channel & 15u);
         first = raw->data.note.note;
         second = raw->data.note.velocity;
         break;
      case SND_SEQ_EVENT_NOTEOFF:
         status = 0x80u | (raw->data.note.channel & 15u);
         first = raw->data.note.note;
         second = raw->data.note.velocity;
         break;
      case SND_SEQ_EVENT_KEYPRESS:
         status = 0xa0u | (raw->data.note.channel & 15u);
         first = raw->data.note.note;
         second = raw->data.note.velocity;
         break;
      case SND_SEQ_EVENT_CONTROLLER:
         status = 0xb0u | (raw->data.control.channel & 15u);
         first = (uint8_t)raw->data.control.param;
         second = (uint8_t)raw->data.control.value;
         break;
      case SND_SEQ_EVENT_PGMCHANGE:
         status = 0xc0u | (raw->data.control.channel & 15u);
         first = (uint8_t)raw->data.control.value;
         second = 0;
         break;
      case SND_SEQ_EVENT_CHANPRESS:
         status = 0xd0u | (raw->data.control.channel & 15u);
         first = (uint8_t)raw->data.control.value;
         second = 0;
         break;
      case SND_SEQ_EVENT_PITCHBEND: {
         const int bend = CLAMP(raw->data.control.value + 8192, 0, 16383);
         status = 0xe0u | (raw->data.control.channel & 15u);
         first = bend & 127u;
         second = (bend >> 7u) & 127u;
         break;
      }
      default:
         return;
   }
   rr_midi_event_t e;
   if (rr_midi_decode_short(in->id, status, first, second, &e)) {
      in->event(&e, in->user);
   }
}
static gpointer midi_pump(gpointer opaque) {
   midi_input_t *in = opaque;
   const int count = snd_seq_poll_descriptors_count(in->seq, POLLIN);
   if (count <= 0) {
      goto disconnected;
   }
   struct pollfd *fds = g_new0(struct pollfd, (size_t)count);
   if (snd_seq_poll_descriptors(in->seq, fds, count, POLLIN) < 0) {
      g_free(fds);
      goto disconnected;
   }
   unsigned health = 0;
   while (g_atomic_int_get(&in->running)) {
      const int ready = poll(fds, (nfds_t)count, 100);
      if (ready > 0) {
         snd_seq_event_t *raw;
         int result;
         while ((result = snd_seq_event_input(in->seq, &raw)) >= 0) {
            if (raw->source.client == in->source_client &&
                raw->source.port == in->source_port) {
               midi_translate(in, raw);
            }
         }
         if (result != -EAGAIN) {
            break;
         }
      } else if (ready < 0 && errno != EINTR) {
         break;
      }
      if (++health >= 10) {
         health = 0;
         if (!midi_port_exists(in)) {
            break;
         }
      }
   }
   g_free(fds);
disconnected:
   if (g_atomic_int_get(&in->running) && in->present) {
      in->disconnected = true;
      in->present(in->id, false, in->user);
   }
   return NULL;
}
static void *midi_open(const char *device, rr_midi_event_fn event,
                       rr_midi_present_fn present, void *user) {
   int client, port;
   char junk;
   if (!device || sscanf(device, "alsa:%d:%d%c",
                         &client, &port, &junk) != 2 ||
       client < 0 || port < 0 || !event) {
      return NULL;
   }
   midi_input_t *in = calloc(1, sizeof(*in));
   if (!in) {
      return NULL;
   }
   in->source_client = client;
   in->source_port = port;
   in->event = event;
   in->present = present;
   in->user = user;
   snprintf(in->id, sizeof(in->id), "%s", device);
   if (snd_seq_open(&in->seq, "default", SND_SEQ_OPEN_INPUT,
                    SND_SEQ_NONBLOCK) < 0) {
      free(in);
      return NULL;
   }
   snd_seq_set_client_name(in->seq, "RustyRig MIDI");
   in->port = snd_seq_create_simple_port(in->seq, "Control input",
      SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
      SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
   if (in->port < 0 ||
       snd_seq_connect_from(in->seq, in->port, client, port) < 0) {
      snd_seq_close(in->seq);
      free(in);
      return NULL;
   }
   g_atomic_int_set(&in->running, 1);
   if (present) {
      present(in->id, true, user);
   }
   in->thread = g_thread_new("rr-midi-alsa", midi_pump, in);
   return in;
}
static void midi_close(void *opaque) {
   midi_input_t *in = opaque;
   if (!in) {
      return;
   }
   g_atomic_int_set(&in->running, 0);
   if (in->thread) {
      g_thread_join(in->thread);
   }
   snd_seq_close(in->seq);
   if (!in->disconnected && in->present) {
      in->present(in->id, false, in->user);
   }
   free(in);
}
#define MIDI_PLATFORM "alsa-seq"
#endif

#if defined(_WIN32)
__declspec(dllexport)
#endif
const rr_midi_backend_t *rr_midi_backend_v1(void) {
   static const rr_midi_backend_t backend = {
      .abi = RR_MIDI_ABI,
      .size = sizeof(rr_midi_backend_t),
      .platform = MIDI_PLATFORM,
      .enumerate = midi_enumerate,
      .open_input = midi_open,
      .close_input = midi_close
   };
   return &backend;
}
