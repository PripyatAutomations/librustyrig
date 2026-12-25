// SPDX-License-Identifier: GPL-2.0-only
/* Portable hardware smoke tool. The same module/event ABI is usable from
 * a local client or a remote/server daemon; no audio or radio is opened. */
#include <librustyrig/midi.h>
#include <glib.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef RR_MIDI_DEFAULT_MODULE
#define RR_MIDI_DEFAULT_MODULE "rrmidi-alsa.so"
#endif
static volatile sig_atomic_t stopping;
static void interrupt_handler(int signal_number) {
   (void)signal_number;
   stopping = 1;
}
static void control_changed(const char *source, bool valid,
                            double volts, bool gate, void *user) {
   (void)user;
   printf("%-36s %s  %5.2f V  gate=%d\n",
          source, valid ? "LIVE" : "GONE", volts, gate);
   fflush(stdout);
}
static void midi_received(const rr_midi_event_t *event, void *user) {
   rr_midi_control_bank_event(user, event);
}
static void midi_presence(const char *device, bool present, void *user) {
   fprintf(stderr, "MIDI %s: %s\n", present ? "connected" : "disconnected",
           device);
   if (present) {
      rr_midi_control_bank_connect(user, device);
   } else {
      rr_midi_control_bank_disconnect(user, device);
   }
}
int main(int argc, char **argv) {
   const char *module = getenv("RR_MIDI_MODULE");
   if (!module || !*module) {
      module = RR_MIDI_DEFAULT_MODULE;
   }
   char error[256];
   rr_midi_host_t *host = rr_midi_host_load(module, error, sizeof(error));
   if (!host) {
      fprintf(stderr, "MIDI module unavailable (%s): %s\n", module, error);
      return 1;
   }
   if (argc < 2 || !strcmp(argv[1], "list")) {
      const size_t count = rr_midi_host_enumerate(host, NULL, 0);
      rr_midi_device_t *devices = g_new0(rr_midi_device_t, count ? count : 1);
      const size_t found = rr_midi_host_enumerate(host, devices, count);
      printf("MIDI backend: %s; %zu input ports\n",
             rr_midi_host_platform(host), found);
      for (size_t i = 0; i < found && i < count; i++) {
         printf("%-25s %s\n", devices[i].id, devices[i].name);
      }
      g_free(devices);
      rr_midi_host_unload(host);
      return 0;
   }
   if (argc < 3 || strcmp(argv[1], "watch")) {
      fprintf(stderr,
         "Usage: rrmidi-monitor [list | watch DEVICE_ID [ALIAS]]\n"
         "Set RR_MIDI_MODULE to override the installed backend path.\n");
      rr_midi_host_unload(host);
      return 2;
   }
   rr_midi_control_bank_t *bank = rr_midi_control_bank_new(control_changed, NULL);
   if (!bank) {
      rr_midi_host_unload(host);
      return 1;
   }
   if (argc > 3 && !rr_midi_control_bank_alias(bank, argv[2], argv[3])) {
      fprintf(stderr, "Invalid or conflicting MIDI controller alias\n");
      rr_midi_control_bank_free(bank);
      rr_midi_host_unload(host);
      return 2;
   }
   if (!rr_midi_host_open_input(host, argv[2], midi_received,
                                midi_presence, bank)) {
      fprintf(stderr, "MIDI input %s unavailable or permission denied\n",
              argv[2]);
      rr_midi_control_bank_free(bank);
      rr_midi_host_unload(host);
      return 1;
   }
   signal(SIGINT, interrupt_handler);
   signal(SIGTERM, interrupt_handler);
   while (!stopping) {
      g_usleep(100000);
   }
   rr_midi_host_unload(host);
   rr_midi_control_bank_free(bank);
   return 0;
}
