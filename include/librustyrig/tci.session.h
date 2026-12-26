/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RUSTYRIG_TCI_SESSION_H
#define RUSTYRIG_TCI_SESSION_H
#include <librustyrig/tci.h>
/* A TCI connection never grants PTT or a PCM route by itself.
 * Application callbacks authorize each requested operation against its
 * specific virtual rig or server rig, remote profile and graph. */
typedef enum {
   RR_TCI_NOOP=0, RR_TCI_INVALID,
   RR_TCI_SET_VFO, RR_TCI_SET_MODE, RR_TCI_SET_DDS,
   RR_TCI_REQUEST_TRX, RR_TCI_AUDIO_START, RR_TCI_AUDIO_STOP,
   RR_TCI_IQ_START, RR_TCI_IQ_STOP,
   RR_TCI_AUDIO_RATE, RR_TCI_IQ_RATE,
   RR_TCI_AUDIO_CHANNELS, RR_TCI_AUDIO_FORMAT
} rr_tci_operation_t;
typedef struct {
   rr_tci_operation_t operation;
   unsigned receiver, channel;
   uint64_t frequency_hz;
   unsigned value; /* sample rate, channel count or format */
   bool transmit;
   char modulation[16];
} rr_tci_request_t;
/* Query-only commands return NOOP; malformed known commands return INVALID.
 * The caller explicitly decides if control/PTT is permitted. */
rr_tci_operation_t rr_tci_request_decode(const rr_tci_command_t *command,
                                         rr_tci_request_t *out);
#endif
