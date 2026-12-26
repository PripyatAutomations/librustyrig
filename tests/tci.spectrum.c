/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/tci.spectrum.h>
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
int main(void) {
   float samples[2*RR_BRIDGE_SPECTRUM_BINS]={0};
   rr_iq_buffer_t iq={
      .samples=samples,.frames=RR_BRIDGE_SPECTRUM_BINS,
      .stream={.sample_rate_hz=48000,.center_hz=14074000,
               .bandwidth_hz=48000,.format=RR_IQ_CF32,.channels=1}
   };
   rr_bridge_spectrum_row row={0};
   for(unsigned i=0;i<RR_BRIDGE_SPECTRUM_BINS;i++) {
      const float phase=6.2831853071795864769f*128.f*
                        (float)i/RR_BRIDGE_SPECTRUM_BINS;
      samples[2*i]=cosf(phase);
      samples[2*i+1]=sinf(phase);
   }
   assert(rr_tci_spectrum_from_iq(&iq,17,&row));
   assert(rr_bridge_spectrum_valid(&row));
   assert(row.low_hz==14050000 && row.high_hz==14098000);
   assert(row.sequence==17);
   assert(row.power[512+128]>220);
   assert(row.power[512+128]>row.power[512]);
   assert(row.power[512+128]>row.power[512+64]);
   iq.frames=1023;
   assert(!rr_tci_spectrum_from_iq(&iq,18,&row));
   iq.frames=1024;
   iq.stream.format=RR_IQ_CS16;
   assert(!rr_tci_spectrum_from_iq(&iq,18,&row));
   iq.stream.format=RR_IQ_CF32;
   samples[0]=NAN;
   assert(!rr_tci_spectrum_from_iq(&iq,18,&row));
   return 0;
}
