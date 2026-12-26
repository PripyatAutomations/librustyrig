/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/tci.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
   const char *vfo="VFO:0,0,14074000;";
   rr_tci_command_t c={0};
   assert(rr_tci_command_parse(vfo,strlen(vfo),&c));
   assert(!strcmp(c.name,"vfo") && c.argc==3);
   char text[256]={0};
   assert(rr_tci_command_format(&c,text,sizeof(text))==strlen(vfo));
   assert(!strcmp(text,"vfo:0,0,14074000;"));
   assert(rr_tci_command_parse("start;",6,&c) && c.argc==0);
   assert(!rr_tci_command_parse("vfo:0,,123;",11,&c));
   assert(!rr_tci_command_parse("vfo:0,2",7,&c));
   rr_tci_stream_t s={.receiver=0,.sample_rate=48000,
      .format=RR_TCI_FLOAT32,.type=RR_TCI_RX_AUDIO_STREAM,
      .length=4,.channels=2,.payload_size=16};
   uint8_t packet[RR_TCI_HEADER_SIZE+16];
   assert(rr_tci_stream_header(&s,packet));
   memset(packet+RR_TCI_HEADER_SIZE,0,16);
   rr_tci_stream_t decoded={0};
   assert(rr_tci_stream_parse(packet,sizeof(packet),&decoded));
   assert(decoded.payload_samples==4 && !decoded.length_is_frames);
   assert(!rr_tci_stream_parse(packet,sizeof(packet)-1,&decoded));
   s.length=2;
   assert(rr_tci_stream_header(&s,packet));
   assert(rr_tci_stream_parse(packet,sizeof(packet),&decoded));
   assert(decoded.length_is_frames && decoded.payload_samples==4);
   s.type=RR_TCI_TX_CHRONO;s.length=2048;s.payload_size=0;
   assert(rr_tci_stream_header(&s,packet));
   assert(rr_tci_stream_parse(packet,RR_TCI_HEADER_SIZE,&decoded));
   assert(decoded.type==RR_TCI_TX_CHRONO && decoded.payload_samples==0);
   /* Packet framing is independent of graph authority and PTT. */
   const float mono_pcm[]={-1.f,0.f,1.f};
   uint8_t tx[RR_TCI_HEADER_SIZE+12]={0};
   size_t tx_size=rr_tci_tx_audio_packet(2,48000,1,mono_pcm,3,
                                       tx,sizeof(tx));
   assert(tx_size==RR_TCI_HEADER_SIZE+6);
   assert(rr_tci_stream_parse(tx,tx_size,&decoded));
   assert(decoded.type==RR_TCI_TX_AUDIO_STREAM &&
          decoded.receiver==2 && decoded.sample_rate==48000 &&
          decoded.channels==1 && decoded.payload_samples==3);
   assert(tx[RR_TCI_HEADER_SIZE]==1 && tx[RR_TCI_HEADER_SIZE+1]==128);
   assert(tx[RR_TCI_HEADER_SIZE+2]==0 &&
          tx[RR_TCI_HEADER_SIZE+3]==0);
   assert(tx[RR_TCI_HEADER_SIZE+4]==255 &&
          tx[RR_TCI_HEADER_SIZE+5]==127);
   assert(!rr_tci_tx_audio_packet(2,44100,1,mono_pcm,3,tx,sizeof(tx)));
   assert(!rr_tci_tx_audio_packet(8,48000,1,mono_pcm,3,tx,sizeof(tx)));
   assert(!rr_tci_tx_audio_packet(2,48000,1,mono_pcm,3,tx,64));
   const float stereo_pcm[]={-1.f,1.f};
   tx_size=rr_tci_tx_audio_packet(0,48000,2,stereo_pcm,1,
                                  tx,sizeof(tx));
   assert(tx_size==RR_TCI_HEADER_SIZE+4 &&
          rr_tci_stream_parse(tx,tx_size,&decoded));
   assert(decoded.channels==2 && decoded.length==2);
   puts("TCI protocol codec OK");
   return 0;
}
