/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/tci.iq.h>
#include <math.h>
#include <string.h>
static uint32_t load_le(const uint8_t *p,unsigned width) {
   uint32_t value=0;
   for(unsigned i=0;i<width;i++) value|=(uint32_t)p[i]<<(8u*i);
   return value;
}
static float sample(const uint8_t *p,unsigned format,bool *valid) {
   if(format==RR_TCI_FLOAT32) {
      uint32_t bits=load_le(p,4);
      float value=0;
      memcpy(&value,&bits,sizeof(value));
      if(!isfinite(value)) { *valid=false; return 0; }
      return fmaxf(-1.f,fminf(1.f,value));
   }
   if(format==RR_TCI_INT16) {
      uint32_t raw=load_le(p,2);
      int32_t value=raw&0x8000u?(int32_t)raw-65536:(int32_t)raw;
      return (float)value/32768.f;
   }
   if(format==RR_TCI_INT24) {
      uint32_t raw=load_le(p,3);
      int32_t value=raw&0x800000u?(int32_t)raw-16777216:(int32_t)raw;
      return (float)value/8388608.f;
   }
   if(format==RR_TCI_INT32) {
      uint32_t raw=load_le(p,4);
      int64_t value=raw&0x80000000u?(int64_t)raw-4294967296LL:(int64_t)raw;
      return (float)((double)value/2147483648.);
   }
   *valid=false;
   return 0;
}
size_t rr_tci_samples_to_float(const rr_tci_stream_t *s,
                               float *scratch,size_t capacity) {
   if(!s || !scratch || !s->payload || !s->payload_samples ||
      s->codec!=0 || s->channels<1u || s->channels>2u ||
      s->type==RR_TCI_TX_CHRONO || s->type>RR_TCI_LINEOUT_STREAM ||
      s->sample_rate<8000u || s->sample_rate>768000u ||
      s->payload_samples>capacity)return 0;
   const unsigned width=rr_tci_sample_bytes(s->format);
   if(!width || s->payload_size!=(size_t)s->payload_samples*width ||
      s->payload_samples%s->channels)return 0;
   bool valid=true;
   for(size_t i=0;i<s->payload_samples;i++) {
      scratch[i]=sample(s->payload+i*width,s->format,&valid);
      if(!valid)return 0;
   }
   return s->payload_samples;
}
size_t rr_tci_iq_to_graph(const rr_tci_stream_t *s,
                          uint64_t center_hz,uint64_t first_sample,
                          float *scratch,size_t capacity,rr_iq_buffer_t *view) {
   if(!s || !view || !scratch || !s->payload ||
      s->type!=RR_TCI_IQ_STREAM || s->codec!=0 ||
      s->channels!=2u || !s->payload_samples ||
      (s->payload_samples&1u) || s->sample_rate<8000u ||
      s->sample_rate>768000u)return 0;
   const unsigned width=rr_tci_sample_bytes(s->format);
   const size_t frames=s->payload_samples/2u;
   if(!width || frames>capacity || s->payload_size!=
      (size_t)s->payload_samples*width ||
      first_sample>UINT64_MAX-frames)return 0;
   /* The validated scalar count is sufficient; multiplying an
    * arbitrary caller-supplied capacity could overflow size_t. */
   if(rr_tci_samples_to_float(s,scratch,s->payload_samples)!=
      s->payload_samples)return 0;
   rr_iq_buffer_t result={
      .samples=scratch,.frames=frames,.first_sample=first_sample,
      .stream={.sample_rate_hz=s->sample_rate,.center_hz=center_hz,
               .bandwidth_hz=s->sample_rate,
               .format=RR_IQ_CF32,.channels=1}
   };
   if(!rr_iq_stream_valid(&result.stream))return 0;
   *view=result;
   return frames;
}
