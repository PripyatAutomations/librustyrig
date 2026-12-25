// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/midi.h>
#include <glib.h>
#include <gmodule.h>
#include <stdio.h>
#include <string.h>

struct rr_midi_host {
   GModule *module;
   const rr_midi_backend_t *backend;
   void *input;
};

bool rr_midi_decode_short(const char *device, uint8_t status,
                          uint8_t data1, uint8_t data2,
                          rr_midi_event_t *out) {
   if (!device || !*device || strlen(device) >= RR_MIDI_DEVICE_ID_MAX ||
       !out || status < 0x80 || status >= 0xf0 ||
       data1 > 127 || data2 > 127) {
      return false;
   }
   rr_midi_event_t event = {0};
   g_strlcpy(event.device, device, sizeof(event.device));
   event.channel = status & 15u;
   event.number = data1;
   event.value = data2;
   switch (status & 0xf0u) {
      case 0x80:
         event.kind = RR_MIDI_NOTE_OFF;
         break;
      case 0x90:
         event.kind = data2 ? RR_MIDI_NOTE_ON : RR_MIDI_NOTE_OFF;
         break;
      case 0xa0:
         event.kind = RR_MIDI_POLY_PRESSURE;
         break;
      case 0xb0:
         event.kind = RR_MIDI_CC;
         break;
      case 0xc0:
         event.kind = RR_MIDI_PROGRAM_CHANGE;
         event.value = data1;
         event.number = 0;
         break;
      case 0xd0:
         event.kind = RR_MIDI_CHANNEL_PRESSURE;
         event.value = data1;
         event.number = 0;
         break;
      case 0xe0:
         event.kind = RR_MIDI_PITCH_BEND;
         event.number = 0;
         event.value = (uint16_t)((uint16_t)data1 | ((uint16_t)data2 << 7u));
         break;
      default:
         return false;
   }
   *out = event;
   return true;
}

double rr_midi_voltage(const rr_midi_event_t *e) {
   if (!e) {
      return 0.;
   }
   if (e->kind == RR_MIDI_NOTE_OFF) {
      return 0.;
   }
   if (e->kind == RR_MIDI_PITCH_BEND) {
      return 10. * (double)e->value / 16383.;
   }
   return 10. * (double)(e->value > 127 ? 127 : e->value) / 127.;
}

bool rr_midi_gate(const rr_midi_event_t *e) {
   if (!e || e->kind == RR_MIDI_NOTE_OFF) {
      return false;
   }
   if (e->kind == RR_MIDI_NOTE_ON) {
      return e->value > 0;
   }
   if (e->kind == RR_MIDI_CC) {
      return e->value >= 64;
   }
   return rr_midi_voltage(e) >= 5.;
}

static bool midi_alias_valid(const char *alias) {
   if (!alias || !*alias || strlen(alias) > 24u) {
      return false;
   }
   for (const unsigned char *p = (const unsigned char *)alias; *p; p++) {
      if (!(g_ascii_isalnum(*p) || *p == '_' || *p == '-')) {
         return false;
      }
   }
   return true;
}

bool rr_midi_source_id_named(const rr_midi_event_t *e, const char *alias,
                             char *out, size_t size) {
   if (!out || !size) {
      return false;
   }
   out[0] = 0;
   if (!e || !e->device[0] ||
       !memchr(e->device, 0, sizeof(e->device)) ||
       e->channel >= 16 ||
       (alias && *alias && !midi_alias_valid(alias))) {
      return false;
   }
   uint32_t hash = UINT32_C(2166136261);
   if (!alias || !*alias) {
      /* Unbound devices get a temporary source identity; a saved graph
       * uses a stable, user-selected logical controller alias instead. */
      for (const unsigned char *p = (const unsigned char *)e->device; *p; p++) {
         hash = (hash ^ *p) * UINT32_C(16777619);
      }
   }
   const char *kind = NULL;
   switch (e->kind) {
      case RR_MIDI_NOTE_ON:
      case RR_MIDI_NOTE_OFF: kind = "note"; break;
      case RR_MIDI_POLY_PRESSURE: kind = "poly"; break;
      case RR_MIDI_CC: kind = "cc"; break;
      case RR_MIDI_PROGRAM_CHANGE: kind = "program"; break;
      case RR_MIDI_CHANNEL_PRESSURE: kind = "pressure"; break;
      case RR_MIDI_PITCH_BEND: kind = "bend"; break;
      default: return false;
   }
   const int length = alias && *alias ?
      snprintf(out, size, "midi.%s.ch%u.%s%03u",
               alias, (unsigned)e->channel + 1u,
               kind, (unsigned)e->number) :
      snprintf(out, size, "midi.%08x.ch%u.%s%03u",
               hash, (unsigned)e->channel + 1u,
               kind, (unsigned)e->number);
   return length > 0 && (size_t)length < size;
}

bool rr_midi_source_id(const rr_midi_event_t *event,
                       char *out, size_t size) {
   return rr_midi_source_id_named(event, NULL, out, size);
}

size_t rr_midi_feed(rr_midi_stream_t *stream, const char *device,
                    const uint8_t *bytes, size_t length,
                    rr_midi_event_fn callback, void *user) {
   if (!stream || !device || !bytes) {
      return 0;
   }
   size_t delivered = 0;
   for (size_t i = 0; i < length; i++) {
      const uint8_t byte = bytes[i];
      if (byte >= 0xf8u) {
         continue; /* realtime can appear inside a channel message */
      }
      if (byte >= 0x80u) {
         if (byte >= 0xf0u) {
            stream->status = 0;
            stream->have = 0;
            stream->sysex = byte == 0xf0u;
         } else {
            stream->sysex = false;
            stream->status = byte;
            stream->have = 0;
         }
         continue;
      }
      if (stream->sysex || !stream->status) {
         continue;
      }
      const bool one_byte = (stream->status & 0xf0u) == 0xc0u ||
                            (stream->status & 0xf0u) == 0xd0u;
      if (!stream->have) {
         stream->data1 = byte;
         stream->have = 1;
         if (!one_byte) {
            continue;
         }
      }
      if (one_byte || stream->have == 1) {
         rr_midi_event_t e;
         if (rr_midi_decode_short(device, stream->status,
                                  stream->data1, one_byte ? 0 : byte, &e)) {
            if (callback) {
               callback(&e, user);
            }
            delivered++;
         }
         stream->have = 0; /* preserve running status */
      }
   }
   return delivered;
}

struct rr_midi_control_bank {
   GMutex mutex;
   GHashTable *live;    /* source name -> originating device ID */
   GHashTable *aliases; /* physical device ID -> persistent user alias */
   GHashTable *offline; /* disarmed until a new present=true notification */
   rr_midi_control_fn notify;
   void *user;
};

rr_midi_control_bank_t *rr_midi_control_bank_new(
   rr_midi_control_fn notify, void *user) {
   if (!notify) {
      return NULL;
   }
   rr_midi_control_bank_t *bank = g_new0(rr_midi_control_bank_t, 1);
   g_mutex_init(&bank->mutex);
   bank->live = g_hash_table_new_full(
      g_str_hash, g_str_equal, g_free, g_free);
   bank->aliases = g_hash_table_new_full(
      g_str_hash, g_str_equal, g_free, g_free);
   bank->offline = g_hash_table_new_full(
      g_str_hash, g_str_equal, g_free, NULL);
   bank->notify = notify;
   bank->user = user;
   return bank;
}

bool rr_midi_control_bank_alias(rr_midi_control_bank_t *bank,
                                const char *device, const char *alias) {
   if (!bank || !device || !*device ||
       strlen(device) >= RR_MIDI_DEVICE_ID_MAX ||
       !midi_alias_valid(alias)) {
      return false;
   }
   bool accepted = true;
   g_mutex_lock(&bank->mutex);
   GHashTableIter iter;
   gpointer key, value;
   g_hash_table_iter_init(&iter, bank->live);
   while (g_hash_table_iter_next(&iter, &key, &value)) {
      if (!strcmp(value, device)) {
         accepted = false; /* never rename a still-active source */
         break;
      }
   }
   g_hash_table_iter_init(&iter, bank->aliases);
   while (accepted && g_hash_table_iter_next(&iter, &key, &value)) {
      if (strcmp(key, device) && !strcmp(value, alias)) {
         accepted = false; /* two controllers cannot share a graph alias */
      }
   }
   if (accepted) {
      g_hash_table_replace(bank->aliases, g_strdup(device), g_strdup(alias));
   }
   g_mutex_unlock(&bank->mutex);
   return accepted;
}

void rr_midi_control_bank_connect(rr_midi_control_bank_t *bank,
                                  const char *device) {
   if (!bank || !device || !*device) {
      return;
   }
   g_mutex_lock(&bank->mutex);
   g_hash_table_remove(bank->offline, device);
   g_mutex_unlock(&bank->mutex);
}

void rr_midi_control_bank_event(rr_midi_control_bank_t *bank,
                                const rr_midi_event_t *event) {
   if (!bank || !event || !event->device[0] ||
       !memchr(event->device, 0, sizeof(event->device))) {
      return;
   }
   g_mutex_lock(&bank->mutex);
   if (g_hash_table_contains(bank->offline, event->device)) {
      g_mutex_unlock(&bank->mutex);
      return;
   }
   const char *alias = g_hash_table_lookup(bank->aliases, event->device);
   char source[96];
   if (rr_midi_source_id_named(event, alias, source, sizeof(source))) {
      /* Bound the number of live sources exposed by a single device. */
      const bool allowed = g_hash_table_contains(bank->live, source) ||
                           g_hash_table_size(bank->live) < 2048u;
      if (allowed) {
         g_hash_table_replace(bank->live, g_strdup(source),
                              g_strdup(event->device));
         /* Callback notifications are deliberately serialized with unplug
          * invalidation: a late HIGH must never follow device removal.
          * Callbacks must queue into the host reactor, not reenter bank. */
         bank->notify(source, true, rr_midi_voltage(event),
                      rr_midi_gate(event), bank->user);
      }
   }
   g_mutex_unlock(&bank->mutex);
}

void rr_midi_control_bank_disconnect(rr_midi_control_bank_t *bank,
                                     const char *device) {
   if (!bank || !device || !*device) {
      return;
   }
   g_mutex_lock(&bank->mutex);
   g_hash_table_add(bank->offline, g_strdup(device));
   GHashTableIter iter;
   gpointer key, value;
   g_hash_table_iter_init(&iter, bank->live);
   while (g_hash_table_iter_next(&iter, &key, &value)) {
      if (!strcmp((const char *)value, device)) {
         char source[96];
         g_strlcpy(source, key, sizeof(source));
         g_hash_table_iter_remove(&iter);
         bank->notify(source, false, 0., false, bank->user);
      }
   }
   g_mutex_unlock(&bank->mutex);
}

void rr_midi_control_bank_free(rr_midi_control_bank_t *bank) {
   if (!bank) {
      return;
   }
   /* Stop/unload the backend before freeing this bank; a callback may
    * otherwise race it on the OS's MIDI/ALSA thread. */
   g_hash_table_destroy(bank->live);
   g_hash_table_destroy(bank->aliases);
   g_hash_table_destroy(bank->offline);
   g_mutex_clear(&bank->mutex);
   g_free(bank);
}

rr_midi_host_t *rr_midi_host_load(const char *path,
                                 char *error, size_t capacity) {
   if (error && capacity) {
      error[0] = 0;
   }
   if (!path || !*path || !g_module_supported()) {
      if (error && capacity) {
         g_strlcpy(error, "MIDI module path missing or module loading unsupported",
                   capacity);
      }
      return NULL;
   }
   GModule *module = g_module_open(path, G_MODULE_BIND_LOCAL);
   if (!module) {
      if (error && capacity) {
         g_strlcpy(error, g_module_error(), capacity);
      }
      return NULL;
   }
   rr_midi_backend_entry_fn entry = NULL;
   const rr_midi_backend_t *ops = NULL;
   if (!g_module_symbol(module, RR_MIDI_BACKEND_SYMBOL, (gpointer *)&entry) ||
       !entry || !(ops = entry()) ||
       ops->abi != RR_MIDI_ABI ||
       ops->size < offsetof(rr_midi_backend_t, close_input) +
                   sizeof(ops->close_input) ||
       !ops->platform || !ops->enumerate ||
       !ops->open_input || !ops->close_input) {
      if (error && capacity) {
         g_strlcpy(error, "MIDI module ABI mismatch or incomplete driver",
                   capacity);
      }
      g_module_close(module);
      return NULL;
   }
   rr_midi_host_t *host = g_new0(rr_midi_host_t, 1);
   host->module = module;
   host->backend = ops;
   return host;
}

/* Use the optional installed backend without a site administrator
 * setting module paths on each host. Search bounded standard locations,
 * including Debian multiarch library directories and Homebrew prefixes.
 * The caller still chooses which hardware port to open. */
rr_midi_host_t *rr_midi_host_load_installed(char *error, size_t capacity) {
#ifdef _WIN32
   const char *filename = "rrmidi-winmm.dll";
#elif defined(__APPLE__)
   const char *filename = "rrmidi-coremidi.dylib";
#else
   const char *filename = "rrmidi-alsa.so";
#endif
   const char *override = g_getenv("RR_MIDI_MODULE");
   if (override && *override) {
      return rr_midi_host_load(override, error, capacity);
   }
   const char *roots[] = {
      "/usr/lib", "/usr/local/lib", "/opt/homebrew/lib",
      "/opt/local/lib", NULL
   };
   rr_midi_host_t *host = NULL;
#ifdef _WIN32
   /* WinMM provider is packaged alongside the executable on Windows.
    * UNIX daemons never resolve a plugin from their current directory. */
   host = rr_midi_host_load(filename, NULL, 0);
   if (host) {
      return host;
   }
#endif
   for (unsigned i = 0; roots[i]; i++) {
      char *path = g_build_filename(
         roots[i], "rustyrig", "modules", "midi", filename, NULL);
      if (g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
         host = rr_midi_host_load(path, error, capacity);
      }
      g_free(path);
      if (host) {
         return host;
      }
      GDir *root = g_dir_open(roots[i], 0, NULL);
      if (!root) {
         continue;
      }
      const char *entry;
      unsigned examined = 0;
      while ((entry = g_dir_read_name(root)) && examined++ < 2048u) {
         if (!strchr(entry, '-') && !strstr(entry, "linux")) {
            continue;
         }
         path = g_build_filename(roots[i], entry, "rustyrig",
                                 "modules", "midi", filename, NULL);
         if (g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            host = rr_midi_host_load(path, error, capacity);
         }
         g_free(path);
         if (host) {
            break;
         }
      }
      g_dir_close(root);
      if (host) {
         return host;
      }
   }
   if (error && capacity) {
      g_snprintf(error, capacity,
         "Optional %s backend not installed or cannot load. "
         "Install rustyrig-midi on Linux, then refresh devices.",
         filename);
   }
   return NULL;
}

const char *rr_midi_host_platform(const rr_midi_host_t *host) {
   return host && host->backend ? host->backend->platform : NULL;
}
size_t rr_midi_host_enumerate(rr_midi_host_t *host, rr_midi_device_t *out,
                              size_t capacity) {
   return host && host->backend ?
      host->backend->enumerate(out, capacity) : 0;
}
bool rr_midi_host_open_input(rr_midi_host_t *host, const char *device,
                             rr_midi_event_fn callback,
                             rr_midi_present_fn present, void *user) {
   if (!host || !device || !*device || !callback) {
      return false;
   }
   rr_midi_host_close_input(host);
   host->input = host->backend->open_input(device, callback, present, user);
   return host->input != NULL;
}
void rr_midi_host_close_input(rr_midi_host_t *host) {
   if (host && host->input) {
      host->backend->close_input(host->input);
      host->input = NULL;
   }
}
void rr_midi_host_unload(rr_midi_host_t *host) {
   if (host) {
      rr_midi_host_close_input(host);
      g_module_close(host->module);
      g_free(host);
   }
}
