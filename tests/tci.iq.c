/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/tci.iq.h>
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
static void check(unsigned format,const uint8_t *payload,size_t bytes) {
   rr_tci_stream_t s={.receiver=0,.type=RR_TCI_IQ_STREAM,
      .format=format,.codec=0,.sample_rate=48000,.channels=2,
      .length=2,.payload_samples=2,
      .payload=payload,.payload_size=bytes};
   float scratch[4]={0};
   rr_iq_buffer_t result={0};
   assert(rr_tci_iq_to_graph(&s,14074000,123,scratch,2,&result)==1);
   assert(result.frames==1 && result.first_sample==123);
   assert(result.stream.center_hz==14074000 &&
          result.stream.sample_rate_hz==48000 &&
          result.stream.format==RR_IQ_CF32);
   assert(scratch[0]<-0.99f && scratch[1]>0.99f);
   s.channels=1;
   assert(!rr_tci_iq_to_graph(&s,14074000,123,scratch,2,&result));
}
int main(void) {
   const uint8_t pcm16[]={0,128,255,127};
   const uint8_t pcm24[]={0,0,128,255,255,127};
   const uint8_t pcm32[]={0,0,0,128,255,255,255,127};
   const uint8_t floats[]={0,0,128,191,0,0,128,63};
   check(RR_TCI_INT16,pcm16,sizeof(pcm16));
   check(RR_TCI_INT24,pcm24,sizeof(pcm24));
   check(RR_TCI_INT32,pcm32,sizeof(pcm32));
   check(RR_TCI_FLOAT32,floats,sizeof(floats));
   float scratch[4]={0};
   uint8_t nanbuf[]={0,0,192,127,0,0,128,63};
   rr_tci_stream_t s={.type=RR_TCI_IQ_STREAM,.format=RR_TCI_FLOAT32,
      .sample_rate=48000,.channels=2,.length=2,.payload_samples=2,
      .payload=nanbuf,.payload_size=sizeof(nanbuf)};
   rr_iq_buffer_t result={0};
   assert(!rr_tci_iq_to_graph(&s,14074000,0,scratch,2,&result));
   assert(!rr_tci_iq_to_graph(&s,14074000,UINT64_MAX,scratch,2,&result));
   s.payload=pcm16;s.payload_size=sizeof(pcm16);
   s.format=RR_TCI_INT16;
   s.payload_samples=3;
   assert(!rr_tci_iq_to_graph(&s,14074000,0,scratch,2,&result));
   return 0;
}
