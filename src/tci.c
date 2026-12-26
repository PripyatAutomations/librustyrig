/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/tci.h>
#include <ctype.h>
#include <string.h>
#include <math.h>
unsigned rr_tci_sample_bytes(unsigned format) {
   static const unsigned widths[]={2u,3u,4u,4u};
   return format<4u?widths[format]:0u;
}
static bool tci_token(const char *p,size_t n) {
   if(!n)return false;
   for(size_t i=0;i<n;i++) {
      const unsigned char c=(unsigned char)p[i];
      if(c<0x20 || c>0x7e || c==':' || c==',' || c==';')return false;
   }
   return true;
}
bool rr_tci_command_parse(const char *text,size_t size,rr_tci_command_t *out) {
   if(!text || !out || !size || size>RR_TCI_MAX_TEXT ||
      text[size-1]!=';')return false;
   rr_tci_command_t c={0};
   const char *colon=memchr(text,':',size-1);
   const size_t name_len=colon?(size_t)(colon-text):size-1u;
   if(name_len>=sizeof(c.name) || !tci_token(text,name_len))return false;
   for(size_t i=0;i<name_len;i++)
      c.name[i]=(char)tolower((unsigned char)text[i]);
   if(colon) {
      const char *p=colon+1,*end=text+size-1;
      if(p==end)return false;
      while(p<end) {
         const char *comma=memchr(p,',',(size_t)(end-p));
         const char *stop=comma?comma:end;
         const size_t len=(size_t)(stop-p);
         if(c.argc>=RR_TCI_MAX_ARGS || len>=sizeof(c.args[0]) ||
            !tci_token(p,len))return false;
         memcpy(c.args[c.argc++],p,len);
         p=stop+1;
         if(comma && p==end)return false;
      }
   }
   *out=c;return true;
}
size_t rr_tci_command_format(const rr_tci_command_t *cmd,char *out,size_t cap) {
   if(!cmd || !out || !cap || !cmd->name[0] ||
      cmd->argc>RR_TCI_MAX_ARGS)return 0;
   size_t n=strnlen(cmd->name,sizeof(cmd->name));
   if(n>=sizeof(cmd->name) || !tci_token(cmd->name,n) ||
      n+2u>cap)return 0;
   memcpy(out,cmd->name,n);
   if(cmd->argc) {
      if(n+3u>cap)return 0;
      out[n++]=':';
   }
   for(unsigned i=0;i<cmd->argc;i++) {
      size_t len=strnlen(cmd->args[i],sizeof(cmd->args[i]));
      if(len>=sizeof(cmd->args[i]) || !tci_token(cmd->args[i],len) ||
         cap-n < len+(i?1u:0u)+2u)return 0;
      if(i)out[n++]=',';
      memcpy(out+n,cmd->args[i],len);n+=len;
   }
   if(n+2u>cap)return 0;
   out[n++]=';';out[n]=0;return n;
}
static uint32_t load32(const uint8_t *p) {
   return (uint32_t)p[0]|((uint32_t)p[1]<<8)|
          ((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static void store32(uint8_t *p,uint32_t v) {
   p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);
   p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);
}
static bool valid_stream(rr_tci_stream_t *s,size_t bytes) {
   const unsigned width=rr_tci_sample_bytes(s->format);
   if(!width || s->type>RR_TCI_LINEOUT_STREAM ||
      s->receiver>7u || s->codec!=0 || s->channels<1u ||
      s->channels>2u || s->length>RR_TCI_MAX_SAMPLES ||
      s->sample_rate<8000u || s->sample_rate>768000u)return false;
   if(s->type==RR_TCI_TX_CHRONO) {
      if(bytes)return false;
      s->payload_samples=0;return true;
   }
   if(!s->length || bytes%width)return false;
   const size_t samples=bytes/width;
   if(samples==s->length) {
      s->payload_samples=(unsigned)samples;return true;
   }
   if(samples==(size_t)s->length*s->channels) {
      s->payload_samples=(unsigned)samples;
      s->length_is_frames=true;return true;
   }
   return false;
}
bool rr_tci_stream_parse(const void *data,size_t size,rr_tci_stream_t *out) {
   if(!data || !out || size<RR_TCI_HEADER_SIZE ||
      size>RR_TCI_HEADER_SIZE+(size_t)RR_TCI_MAX_SAMPLES*2u*4u)return false;
   const uint8_t *p=data;
   rr_tci_stream_t s={0};
   s.receiver=load32(p);s.sample_rate=load32(p+4);
   s.format=load32(p+8);s.codec=load32(p+12);
   s.crc=load32(p+16);s.length=load32(p+20);
   s.type=load32(p+24);s.channels=load32(p+28);
   s.payload=p+RR_TCI_HEADER_SIZE;
   s.payload_size=size-RR_TCI_HEADER_SIZE;
   if(!valid_stream(&s,s.payload_size))return false;
   *out=s;return true;
}
bool rr_tci_stream_header(const rr_tci_stream_t *in,
                          uint8_t header[RR_TCI_HEADER_SIZE]) {
   if(!in || !header)return false;
   rr_tci_stream_t check=*in;
   if(!valid_stream(&check,in->payload_size))return false;
   memset(header,0,RR_TCI_HEADER_SIZE);
   store32(header,in->receiver);store32(header+4,in->sample_rate);
   store32(header+8,in->format);store32(header+12,in->codec);
   store32(header+16,in->crc);store32(header+20,in->length);
   store32(header+24,in->type);store32(header+28,in->channels);
   return true;
}

/* Pure wire framing, intentionally separate from transport, graph edits
 * and PTT authorization. Frames must have been clocked/resampled upstream;
 * never reinterpret 44.1 kHz or stereo as 48 kHz mono. */
size_t rr_tci_tx_audio_packet(unsigned receiver,unsigned sample_rate,
                             unsigned channels,const float *samples,
                             size_t frames,uint8_t *packet,size_t capacity) {
   if(!samples || !packet || !frames || channels<1u || channels>2u ||
      receiver>7u || (sample_rate!=8000u && sample_rate!=12000u &&
      sample_rate!=24000u && sample_rate!=48000u) ||
      frames>RR_TCI_MAX_SAMPLES/channels)return 0;
   const size_t scalars=frames*channels;
   const size_t bytes=scalars*2u;
   if(capacity<RR_TCI_HEADER_SIZE+bytes)return 0;
   for(size_t i=0;i<scalars;i++)
      if(!isfinite(samples[i]))return 0;
   const rr_tci_stream_t stream={
      .receiver=receiver,.sample_rate=sample_rate,
      .format=RR_TCI_INT16,.codec=0,.crc=0,
      .length=(unsigned)scalars,.type=RR_TCI_TX_AUDIO_STREAM,
      .channels=channels,.payload_size=bytes
   };
   if(!rr_tci_stream_header(&stream,packet))return 0;
   for(size_t i=0;i<scalars;i++) {
      const float x=fmaxf(-1.f,fminf(1.f,samples[i]));
      const int32_t signed_value=(int32_t)lrintf(x*32767.f);
      const uint16_t value=(uint16_t)(int16_t)signed_value;
      packet[RR_TCI_HEADER_SIZE+i*2u]=(uint8_t)value;
      packet[RR_TCI_HEADER_SIZE+i*2u+1u]=(uint8_t)(value>>8);
   }
   return RR_TCI_HEADER_SIZE+bytes;
}
