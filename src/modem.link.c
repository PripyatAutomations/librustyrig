// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/modem-link.h>
#include <string.h>
#include <errno.h>
#include <stdlib.h>
#include <limits.h>


void rr_modem_link_status_init(rr_modem_link_status_t *status) {
   if (!status) return;
   memset(status,0,sizeof(*status));
   status->phase=RR_MODEM_LINK_DOWN;
}
static bool number(const char *s,long minimum,long maximum,long *out) {
   if (!s || !*s) return false;
   if (*s=='+' || (*s=='-' && minimum>=0)) return false;
   errno=0;
   char *end=NULL;
   long n=strtol(s,&end,10);
   if (errno || end==s || *end || n<minimum || n>maximum) return false;
   *out=n;
   return true;
}
bool rr_modem_link_status_feed(rr_modem_link_status_t *status,
    const char *record,size_t length) {
   if (!status || !record) return false;
   if (!length || length>RR_MODEM_LINK_STATUS_MAX) {
      status->rejected++;
      return false;
   }
   char s[RR_MODEM_LINK_STATUS_MAX+1];
   for(size_t i=0;i<length;i++) {
      unsigned char ch=(unsigned char)record[i];
      if ((ch<32 || ch>126) && !(i==length-1 && ch=='\n') &&
          !(i==length-2 && ch=='\r' && record[length-1]=='\n')) {
         status->rejected++;
         return false;
      }
   }
   memcpy(s,record,length);
   while (length && (s[length-1]=='\n' || s[length-1]=='\r')) length--;
   s[length]=0;
   rr_modem_link_status_t next=*status;
   bool accepted=true;
   if (!strncmp(s,"LINK STATE ",11)) {
      static const char *const states[]={"DOWN","IDLE","CONNECTING","CONNECTED","DRAINING","ERROR"};
      unsigned i=0;
      while (i<sizeof(states)/sizeof(states[0]) && strcmp(s+11,states[i])) i++;
      if (i==sizeof(states)/sizeof(states[0])) accepted=false;
      else {
         next.phase=(rr_modem_link_phase_t)i;
         if (next.phase==RR_MODEM_LINK_DOWN || next.phase==RR_MODEM_LINK_ERROR) {
            next.tx_requested=false;
            next.tx_request_ms=0;
            next.buffered_bytes=0;
            next.snr_known=false;
         }
      }
   } else if (!strncmp(s,"LINK SNR ",9)) {
      long n;
      if (!number(s+9,-600,600,&n)) accepted=false;
      else {next.snr_tenths=(int)n; next.snr_known=true;}
   } else if (!strncmp(s,"LINK RATE ",10)) {
      long n;
      if (!number(s+10,0,16000000,&n)) accepted=false;
      else next.rate_bps=(uint32_t)n;
   } else if (!strncmp(s,"LINK BUFFER ",12)) {
      long n;
      if (!number(s+12,0,1048576,&n)) accepted=false;
      else next.buffered_bytes=(uint32_t)n;
   } else if (!strncmp(s,"LINK TX_REQUEST ",16)) {
      long n;
      if (!number(s+16,1,120000,&n)) accepted=false;
      else {next.tx_request_ms=(uint32_t)n;next.tx_requested=true;}
   } else if (!strcmp(s,"LINK TX_DONE")) {
      next.tx_requested=false;
      next.tx_request_ms=0;
   } else accepted=false;
   if (accepted) {
      next.accepted++;
      *status=next;
   } else status->rejected++;
   return accepted;
}

void rr_modem_link_status_stream_init(rr_modem_link_status_stream_t *stream) {
   if (stream) memset(stream,0,sizeof(*stream));
}
void rr_modem_link_status_stream_feed(rr_modem_link_status_stream_t *stream,
    rr_modem_link_status_t *status,const char *bytes,size_t length) {
   if (!stream || !status || (!bytes && length)) return;
   for (size_t i=0;i<length;i++) {
      const char ch=bytes[i];
      if (ch=='\n') {
         if (!stream->discarding) {
            size_t n=stream->used;
            if (n && stream->line[n-1]=='\r') --n;
            (void)rr_modem_link_status_feed(status,stream->line,n);
         }
         stream->used=0;
         stream->discarding=false;
      } else if (!stream->discarding) {
         if (stream->used==RR_MODEM_LINK_STATUS_MAX) {
            stream->discarding=true;
            stream->discarded++;
            status->rejected++;
            stream->used=0;
         } else stream->line[stream->used++]=ch;
      }
   }
}

bool rr_modem_link_ptt_request_ok(const rr_modem_link_authority_t *a) {
   return a && a->engine_tx_reviewed && a->operator_enabled &&
          a->audio_tx_wired && a->ptt_wired;
}
bool rr_modem_link_packet_tx_ok(const rr_modem_link_authority_t *a) {
   return rr_modem_link_ptt_request_ok(a) && a->lease_owned;
}
bool rr_modem_link_pcm_tx_ok(const rr_modem_link_authority_t *a) {
   return rr_modem_link_packet_tx_ok(a) && a->ptt_confirmed &&
          a->radio_tx_active;
}
void rr_modem_link_parser_init(rr_modem_link_parser_t *p) {
   if (!p) return;
   memset(p,0,sizeof(*p));
   rr_kiss_reset(&p->kiss);
   p->phase=RR_MODEM_LINK_DOWN;
}
typedef struct {
   rr_modem_link_parser_t *parser;
   rr_modem_link_rx_fn receive;
   void *user;
} callback_ctx_t;
static void rx_frame(void *ctx,uint8_t command,const uint8_t *frame,size_t length) {
   callback_ctx_t *c=ctx;
   if ((command & 15u) != RR_MODEM_LINK_KISS_DATA) {
      c->parser->rejected_commands++;
      return;
   }
   c->parser->received++;
   if (c->receive) c->receive(c->user,command>>4,frame,length);
}
void rr_modem_link_parser_feed(rr_modem_link_parser_t *p,
    const uint8_t *bytes,size_t length,rr_modem_link_rx_fn receive,void *user) {
   if (!p || (!bytes && length)) return;
   callback_ctx_t ctx={p,receive,user};
   rr_kiss_feed(&p->kiss,bytes,length,rx_frame,&ctx);
}
size_t rr_modem_link_kiss_encode_tx(const rr_modem_link_authority_t *a,
    uint8_t port,const uint8_t *packet,size_t length,
    uint8_t *out,size_t capacity) {
   if (!rr_modem_link_packet_tx_ok(a) || port>15 || !packet ||
       !length || length>RR_MODEM_LINK_MAX_PACKET || !out) return 0;
   return rr_kiss_encode((uint8_t)(port<<4),packet,length,out,capacity);
}
