/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/tci.spectrum.h>
#include <math.h>
#include <string.h>
#define N RR_BRIDGE_SPECTRUM_BINS
static void fft1024(float re[N],float im[N]) {
   for(unsigned i=1,j=0;i<N;i++) {
      unsigned bit=N>>1;
      while(j&bit) {j^=bit;bit>>=1;}
      j^=bit;
      if(i<j) {
         float x=re[i];re[i]=re[j];re[j]=x;
         x=im[i];im[i]=im[j];im[j]=x;
      }
   }
   for(unsigned len=2;len<=N;len<<=1) {
      const float angle=-6.2831853071795864769f/(float)len;
      const float wr=cosf(angle),wi=sinf(angle);
      for(unsigned i=0;i<N;i+=len) {
         float r=1.f,q=0.f;
         for(unsigned j=0;j<len/2u;j++) {
            unsigned a=i+j,b=a+len/2u;
            float tr=r*re[b]-q*im[b],ti=r*im[b]+q*re[b];
            re[b]=re[a]-tr;im[b]=im[a]-ti;
            re[a]+=tr;im[a]+=ti;
            float nr=r*wr-q*wi;
            q=r*wi+q*wr;r=nr;
         }
      }
   }
}
bool rr_tci_spectrum_from_iq(const rr_iq_buffer_t *iq,
                             uint32_t sequence,rr_bridge_spectrum_row *row) {
   if(!iq || !row || !iq->samples ||
      iq->frames<N || !rr_iq_stream_valid(&iq->stream) ||
      iq->stream.format!=RR_IQ_CF32 || iq->stream.channels!=1u ||
      iq->stream.sample_rate_hz<8000u || iq->stream.sample_rate_hz>768000u ||
      iq->stream.center_hz<iq->stream.sample_rate_hz/2u ||
      iq->stream.center_hz+iq->stream.sample_rate_hz/2u>
           UINT64_C(10000000000))return false;
   float re[N],im[N];
   const float *samples=iq->samples;
   for(unsigned i=0;i<N;i++) {
      if(!isfinite(samples[2u*i]) || !isfinite(samples[2u*i+1u]))
         return false;
      const float win=0.5f*(1.f-cosf(6.2831853071795864769f*
                                    (float)i/(float)(N-1u)));
      re[i]=samples[2u*i]*win;
      im[i]=samples[2u*i+1u]*win;
   }
   fft1024(re,im);
   rr_bridge_spectrum_row out={.magic=RR_BRIDGE_SPECTRUM_MAGIC,
       .version=1u,.bins=N,.sequence=sequence,
       .low_hz=iq->stream.center_hz-iq->stream.sample_rate_hz/2u,
       .high_hz=iq->stream.center_hz+iq->stream.sample_rate_hz/2u};
   for(unsigned i=0;i<N;i++) {
      const unsigned j=(i+N/2u)%N;
      const float magnitude=(re[j]*re[j]+im[j]*im[j])/
                             ((float)N*(float)N);
      const float db=10.f*log10f(fmaxf(magnitude,1.0e-12f));
      const float scaled=fmaxf(0.f,fminf(255.f,
                                   (db+120.f)*(255.f/120.f)));
      out.power[i]=(uint8_t)lrintf(scaled);
   }
   *row=out;
   return true;
}
