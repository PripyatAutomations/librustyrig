// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_RUSTYRIG_SPECTRUM_EVENT_H
#define RR_RUSTYRIG_SPECTRUM_EVENT_H
#include <librrprotocol/bridge.spectrum.row.h>
/* Local application event: not a network payload or worker IPC frame. */
#define RR_BRIDGE_SPECTRUM_EVENT "client.local-bridge.spectrum"
typedef struct {
   char vfo;
   rr_bridge_spectrum_row row;
} rr_bridge_spectrum_event;
#endif
