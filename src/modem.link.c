// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/modem-link.h>
#include <string.h>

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
   rr_aprs_kiss_reset(&p->kiss);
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
   rr_aprs_kiss_feed(&p->kiss,bytes,length,rx_frame,&ctx);
}
size_t rr_modem_link_kiss_encode_tx(const rr_modem_link_authority_t *a,
    uint8_t port,const uint8_t *packet,size_t length,
    uint8_t *out,size_t capacity) {
   if (!rr_modem_link_packet_tx_ok(a) || port>15 || !packet ||
       !length || length>RR_MODEM_LINK_MAX_PACKET || !out) return 0;
   return rr_aprs_kiss_encode((uint8_t)(port<<4),packet,length,out,capacity);
}
