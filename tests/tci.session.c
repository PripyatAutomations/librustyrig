/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/tci.session.h>
#include <assert.h>
#include <string.h>
static rr_tci_operation_t decode(const char *msg,rr_tci_request_t *r) {
   rr_tci_command_t c={0};
   assert(rr_tci_command_parse(msg,strlen(msg),&c));
   return rr_tci_request_decode(&c,r);
}
int main(void) {
   rr_tci_request_t r={0};
   assert(decode("vfo:0,0,14074000;",&r)==RR_TCI_SET_VFO);
   assert(r.receiver==0 && r.channel==0 && r.frequency_hz==14074000);
   assert(decode("vfo:0,1;",&r)==RR_TCI_NOOP);
   assert(r.operation==RR_TCI_NOOP && !r.transmit &&
          r.frequency_hz==0 && r.receiver==0);
   assert(decode("trx:0,true,tci;",&r)==RR_TCI_REQUEST_TRX);
   assert(r.transmit);
   assert(decode("audio_stream_sample_type:int16;",&r)==RR_TCI_AUDIO_FORMAT);
   assert(r.value==0);
   assert(decode("audio_stream_sample_type:FLOAT32;",&r)==RR_TCI_AUDIO_FORMAT);
   assert(r.value==3);
   assert(decode("audio_stream_sample_type:3;",&r)==RR_TCI_AUDIO_FORMAT);
   assert(r.value==3);
   assert(decode("audio_stream_sample_type:invalid;",&r)==RR_TCI_INVALID);
   assert(r.value==0);
   assert(decode("audio_stream_channels:3;",&r)==RR_TCI_INVALID);
   assert(!r.transmit && r.operation==RR_TCI_NOOP && r.value==0);
   assert(decode("unknown_extension:1;",&r)==RR_TCI_NOOP);
   assert(!r.transmit && r.operation==RR_TCI_NOOP);

   assert(decode("vfo:0,1,-4;",&r)==RR_TCI_INVALID);
   assert(decode("modulation:0,DIGU;",&r)==RR_TCI_SET_MODE);
   assert(!strcmp(r.modulation,"DIGU"));
   assert(decode("trx:0,true,tci;",&r)==RR_TCI_REQUEST_TRX);
   assert(r.transmit); /* Request ONLY: never actual PTT authorization. */
   assert(decode("trx:0,false;",&r)==RR_TCI_REQUEST_TRX && !r.transmit);
   assert(decode("audio_start:0;",&r)==RR_TCI_AUDIO_START);
   assert(decode("iq_start:0;",&r)==RR_TCI_IQ_START);
   assert(decode("iq_samplerate:192000;",&r)==RR_TCI_IQ_RATE && r.value==192000);
   assert(decode("audio_stream_channels:3;",&r)==RR_TCI_INVALID);
   assert(decode("unknown_extension:1;",&r)==RR_TCI_NOOP);
   return 0;
}
