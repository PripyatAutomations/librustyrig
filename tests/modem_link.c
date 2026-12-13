// SPDX-License-Identifier: GPL-2.0-only
/* Zero-dependency proof of the fail-closed packet/TNC worker contract. */
#include <assert.h>
#include <librustyrig/modem-link.h>
#include <stdio.h>
#include <string.h>
typedef struct {unsigned calls;uint8_t port;uint8_t bytes[64];size_t length;} packet_result_t;
static void received(void *ctx,uint8_t port,const uint8_t *bytes,size_t length) {
   packet_result_t *r=ctx;
   assert(length<=sizeof(r->bytes));
   ++r->calls;r->port=port;r->length=length;
   memcpy(r->bytes,bytes,length);
}
typedef struct {unsigned received;size_t length;uint8_t port;uint64_t checksum;} large_packet_result_t;
static void large_received(void *ctx,uint8_t port,const uint8_t *p,size_t length) {
   large_packet_result_t *r=ctx;
   r->received++;
   r->port=port;
   r->length=length;
   r->checksum=0;
   for (size_t i=0;i<length;i++) r->checksum+=p[i];
   assert(p[50]==0xc0 && p[51]==0xdb);
}
int main(void) {
   const uint8_t packet[]={0x23,0xc0,0xdb,0x00,0xff};
   rr_modem_link_authority_t a={0};
   uint8_t wire[2*RR_MODEM_LINK_MAX_PACKET+3]={0};
   /* Merely installing a TX-capable modem can never transmit. */
   assert(!rr_modem_link_ptt_request_ok(&a));
   assert(!rr_modem_link_packet_tx_ok(&a));
   assert(!rr_modem_link_pcm_tx_ok(&a));
   assert(!rr_modem_link_kiss_encode_tx(&a,2,packet,sizeof(packet),wire,sizeof(wire)));
   a.engine_tx_reviewed=true;
   a.operator_enabled=true;
   a.audio_tx_wired=true;
   assert(!rr_modem_link_ptt_request_ok(&a));
   a.ptt_wired=true;
   assert(rr_modem_link_ptt_request_ok(&a));
   assert(!rr_modem_link_packet_tx_ok(&a));
   a.lease_owned=true;
   assert(rr_modem_link_packet_tx_ok(&a));
   assert(!rr_modem_link_pcm_tx_ok(&a)); /* PTT request != echo */
   a.ptt_confirmed=true;
   assert(!rr_modem_link_pcm_tx_ok(&a));
   a.radio_tx_active=true;
   assert(rr_modem_link_pcm_tx_ok(&a));
   size_t size=rr_modem_link_kiss_encode_tx(&a,2,packet,sizeof(packet),wire,sizeof(wire));
   assert(size && wire[0]==0xc0 && wire[size-1]==0xc0);
   rr_modem_link_parser_t p;
   rr_modem_link_parser_init(&p);
   packet_result_t r={0};
   for(size_t i=0;i<size;i++)
      rr_modem_link_parser_feed(&p,wire+i,1,received,&r);
   assert(r.calls==1 && r.port==2 && r.length==sizeof(packet));
   assert(!memcmp(r.bytes,packet,sizeof(packet)));
   /* Large MODEM73 frames must survive escaping/fragmentation without
    * changing the smaller APRS decoder's historical 2 KiB limit. */
   uint8_t large[6144];
   for(size_t i=0;i<sizeof(large);i++) large[i]=(uint8_t)(i%257u);
   large[50]=0xc0; large[51]=0xdb;
   size_t len=rr_modem_link_kiss_encode_tx(&a,0,large,sizeof(large),wire,sizeof(wire));
   assert(len>sizeof(large));
   rr_modem_link_parser_t big;
   rr_modem_link_parser_init(&big);
   large_packet_result_t large_result={0};
   uint64_t expected_sum=0;
   for (size_t i=0;i<sizeof(large);i++) expected_sum+=large[i];
   /* Fragmented generic decoding (no AX.25 interpretation). */
   for (size_t k=0;k<len;k+=73)
      rr_modem_link_parser_feed(&big,wire+k,len-k<73?len-k:73,
                               large_received,&large_result);
   assert(large_result.received==1 && large_result.port==0);
   assert(large_result.length==sizeof(large) && large_result.checksum==expected_sum);
   assert(big.received==1 && !big.kiss.dropped);
   /* APRS parser stays bounded to its legacy maximum. */
   rr_aprs_kiss_decoder_t aprs;
   rr_aprs_kiss_reset(&aprs);
   rr_aprs_kiss_feed(&aprs,wire,len,NULL,NULL);
   assert(aprs.dropped==1);
   assert(!rr_aprs_kiss_encode(0,large,sizeof(large),wire,sizeof(wire)));
   assert(!rr_modem_link_kiss_encode_tx(&a,0,large,
      RR_MODEM_LINK_MAX_PACKET+1u,wire,sizeof(wire)));
   assert(p.received==1 && !p.rejected_commands);
   /* Not every KISS byte sequence is a data packet. Reject modem controls. */
   const uint8_t control[]={0xc0,0x21,0x3f,0xc0};
   rr_modem_link_parser_feed(&p,control,sizeof(control),received,&r);
   assert(p.rejected_commands==1 && r.calls==1);
   /* Truncated escape and overflowing frames do not emit packets. */
   const uint8_t truncated[]={0xc0,0x00,0xdb,0xc0};
   rr_modem_link_parser_feed(&p,truncated,sizeof(truncated),received,&r);
   assert(p.kiss.dropped>0 && r.calls==1);
   /* Every permission disappears on route or radio change. */
   a.radio_tx_active=false;
   assert(!rr_modem_link_pcm_tx_ok(&a));
   a.lease_owned=false;
   assert(!rr_modem_link_packet_tx_ok(&a));
   a.operator_enabled=false;
   assert(!rr_modem_link_ptt_request_ok(&a));
   assert(!rr_modem_link_kiss_encode_tx(&a,0,packet,sizeof(packet),wire,sizeof(wire)));
   /* Packet bounds, channel limit and malformed input are rejected. */
   a=(rr_modem_link_authority_t){true,true,true,true,true,true,true};
   assert(!rr_modem_link_kiss_encode_tx(&a,16,packet,sizeof(packet),wire,sizeof(wire)));
   assert(!rr_modem_link_kiss_encode_tx(&a,1,packet,sizeof(packet),wire,2));
   assert(!rr_modem_link_kiss_encode_tx(&a,1,NULL,sizeof(packet),wire,sizeof(wire)));
   rr_modem_link_status_t status;
   rr_modem_link_status_init(&status);
   assert(status.phase==RR_MODEM_LINK_DOWN);
   const char *event="LINK STATE CONNECTED\n";
   assert(rr_modem_link_status_feed(&status,event,strlen(event)));
   assert(status.phase==RR_MODEM_LINK_CONNECTED);
   assert(rr_modem_link_status_feed(&status,"LINK SNR -127",13));
   assert(status.snr_known && status.snr_tenths==-127);
   assert(rr_modem_link_status_feed(&status,"LINK RATE 6400",14));
   assert(status.rate_bps==6400);
   assert(rr_modem_link_status_feed(&status,"LINK BUFFER 1024",16));
   assert(status.buffered_bytes==1024);
   assert(rr_modem_link_status_feed(&status,"LINK TX_REQUEST 2500",20));
   assert(status.tx_requested && status.tx_request_ms==2500);
   /* Modem's TX request is status only: no host grant or implicit PTT. */
   assert(!rr_modem_link_packet_tx_ok(&(rr_modem_link_authority_t){0}));
   assert(!rr_modem_link_status_feed(&status,"LINK RATE -1",12));
   assert(!rr_modem_link_status_feed(&status,"LINK RATE 6400junk",18));
   assert(!rr_modem_link_status_feed(&status,"LINK PTT 1",10));
   assert(!rr_modem_link_status_feed(&status,"LINK TX_REQUEST 999999",22));
   assert(status.rejected==4 && status.rate_bps==6400);
   assert(rr_modem_link_status_feed(&status,"LINK TX_DONE",12));
   assert(!status.tx_requested);
   assert(rr_modem_link_status_feed(&status,"LINK STATE DOWN",15));
   assert(status.phase==RR_MODEM_LINK_DOWN && !status.snr_known &&
          !status.buffered_bytes);
   rr_modem_link_status_stream_t stream;
   rr_modem_link_status_stream_init(&stream);
   rr_modem_link_status_t streamed;
   rr_modem_link_status_init(&streamed);
   rr_modem_link_status_stream_feed(&stream,&streamed,"LINK STA",8);
   assert(streamed.accepted==0);
   const char *joined="TE CONNECTED\r\nLINK RATE 1200\nLINK SNR -43\n";
   rr_modem_link_status_stream_feed(&stream,&streamed,joined,strlen(joined));
   assert(streamed.accepted==3 && streamed.phase==RR_MODEM_LINK_CONNECTED);
   assert(streamed.rate_bps==1200 && streamed.snr_tenths==-43);
   char flood[RR_MODEM_LINK_STATUS_MAX+30];
   memset(flood,'X',sizeof(flood));
   rr_modem_link_status_stream_feed(&stream,&streamed,flood,sizeof(flood));
   assert(stream.discarding && stream.discarded==1);
   const char *recovery="\nLINK STATE IDLE\n";
   rr_modem_link_status_stream_feed(&stream,&streamed,recovery,strlen(recovery));
   assert(!stream.discarding && streamed.phase==RR_MODEM_LINK_IDLE);
   assert(streamed.accepted==4 && streamed.rejected==1);
   rr_modem_link_status_stream_feed(&stream,&streamed,"LINK TX_RE",10);
   rr_modem_link_status_stream_init(&stream);
   rr_modem_link_status_stream_feed(&stream,&streamed,"LINK TX_DONE\n",13);
   assert(!streamed.tx_requested && streamed.accepted==5);
   puts("PASS: packet KISS framing, bounded parser and fail-closed PTT/TX gate");
   return 0;
}
