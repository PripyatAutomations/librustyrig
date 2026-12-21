// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/kiss.h>
#include <string.h>
#include <stdio.h>
/* One KISS framing engine for APRS and arbitrary packet modems, with
 * separate caller-owned fixed capacities. Neither path allocates. */
static void kiss_feed(uint8_t *buf,size_t cap,size_t *used,
                      bool *active,bool *escape,bool *overflow,unsigned *dropped,
                      const uint8_t *data,size_t n,
                      rr_aprs_kiss_frame_fn callback,void *ctx) {
   if (n && !data) return;
   for (size_t i=0;i<n;i++) {
      uint8_t c=data[i];
      if (c==RR_APRS_KISS_FEND) {
         if (*active && !*overflow && !*escape && *used>1 && callback)
            callback(ctx,buf[0],buf+1,*used-1);
         else if (*overflow || *escape) ++*dropped;
         *active=true;*escape=false;*overflow=false;*used=0;
         continue;
      }
      if (!*active || *overflow) continue;
      if (*escape) {
         *escape=false;
         if (c==RR_APRS_KISS_TFEND) c=RR_APRS_KISS_FEND;
         else if (c==RR_APRS_KISS_TFESC) c=RR_APRS_KISS_FESC;
         else { *overflow=true;continue; }
      } else if (c==RR_APRS_KISS_FESC) {
         *escape=true;
         continue;
      }
      if (*used>=cap) {
         *overflow=true;
         continue;
      }
      buf[(*used)++]=c;
   }
}
void rr_aprs_kiss_reset(rr_aprs_kiss_decoder_t *d) {
   if (d) memset(d,0,sizeof(*d));
}
void rr_aprs_kiss_feed(rr_aprs_kiss_decoder_t *d,const uint8_t *data,size_t n,
                       rr_aprs_kiss_frame_fn callback,void *ctx) {
   if (!d) return;
   kiss_feed(d->buf,sizeof(d->buf),&d->len,&d->active,&d->escape,&d->overflow,
             &d->dropped,data,n,callback,ctx);
}
void rr_kiss_reset(rr_kiss_decoder_t *d) {
   if (d) memset(d,0,sizeof(*d));
}
void rr_kiss_feed(rr_kiss_decoder_t *d,const uint8_t *data,size_t n,
                  rr_aprs_kiss_frame_fn callback,void *ctx) {
   if (!d) return;
   kiss_feed(d->buf,sizeof(d->buf),&d->len,&d->active,&d->escape,&d->overflow,
             &d->dropped,data,n,callback,ctx);
}
static size_t kiss_encode_bounded(uint8_t cmd,const uint8_t *frame,size_t n,
                                 uint8_t *out,size_t cap,size_t max) {
   if (!out || !frame || !n || n+1>max || cap<3) return 0;
   size_t need=3;
   if (cmd==RR_APRS_KISS_FEND || cmd==RR_APRS_KISS_FESC) need++;
   for(size_t i=0;i<n;i++)
      need+=frame[i]==RR_APRS_KISS_FEND || frame[i]==RR_APRS_KISS_FESC?2u:1u;
   if (need>cap) return 0;
   size_t k=0;
   out[k++]=RR_APRS_KISS_FEND;
   for(size_t i=0;i<=n;i++) {
      uint8_t c=i?frame[i-1]:cmd;
      if (c==RR_APRS_KISS_FEND || c==RR_APRS_KISS_FESC) {
         out[k++]=RR_APRS_KISS_FESC;
         out[k++]=c==RR_APRS_KISS_FEND?RR_APRS_KISS_TFEND:RR_APRS_KISS_TFESC;
      } else out[k++]=c;
   }
   out[k++]=RR_APRS_KISS_FEND;
   return k;
}
size_t rr_aprs_kiss_encode(uint8_t cmd,const uint8_t *frame,size_t n,
                           uint8_t *out,size_t capacity) {
   return kiss_encode_bounded(cmd,frame,n,out,capacity,RR_APRS_KISS_MAX_FRAME);
}
size_t rr_kiss_encode(uint8_t cmd,const uint8_t *frame,size_t n,
                      uint8_t *out,size_t capacity) {
   return kiss_encode_bounded(cmd,frame,n,out,capacity,RR_KISS_GENERIC_MAX_FRAME);
}

/* AX.25 addresses carry shifted ASCII with the seventh octet holding
 * the SSID and end-of-address bit. Only unnumbered information (UI)
 * frames with PID 0xF0 are APRS text candidates. */
static bool ax25_address(const uint8_t *p, char *dst, size_t cap) {
   char call[7];
   unsigned count = 0;
   for (unsigned i = 0; i < 6; i++) {
      uint8_t c = p[i] >> 1;
      if (c == ' ' && !count) {
         continue;
      }
      if (c == ' ') {
         for (unsigned j = i + 1; j < 6; j++) {
            if ((p[j] >> 1) != ' ') {
               return false;
            }
         }
         break;
      }
      if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
         return false;
      }
      call[count++] = (char)c;
   }
   if (!count) {
      return false;
   }
   call[count] = 0;
   unsigned ssid = (unsigned)(p[6] >> 1) & 0x0fu;
   int n = ssid ? snprintf(dst, cap, "%s-%u", call, ssid) : snprintf(dst, cap, "%s", call);
   return n > 0 && (size_t)n < cap;
}
bool rr_aprs_ax25_ui_text(const uint8_t *frame, size_t len, char *out, size_t cap) {
   if (!frame || !out || cap < 24 || len < 16) {
      return false;
   }
   char dest[20], source[20];
   if (!ax25_address(frame, dest, sizeof(dest)) || !ax25_address(frame + 7, source, sizeof(source))) {
      return false;
   }
   size_t pos = 14;
   char via[128] = "";
   bool last = frame[13] & 1u;
   unsigned count = 0;
   while (!last) {
      if (count++ >= 8 || pos + 7 > len) {
         return false;
      }
      char digit[20];
      if (!ax25_address(frame + pos, digit, sizeof(digit))) {
         return false;
      }
      size_t used = strlen(via);
      int n = snprintf(via + used, sizeof(via) - used, ",%s", digit);
      if (n < 0 || (size_t)n >= sizeof(via) - used) {
         return false;
      }
      last = frame[pos + 6] & 1u;
      pos += 7;
   }
   if (pos + 2 >= len || frame[pos] != 0x03 || frame[pos + 1] != 0xf0) {
      return false;
   }
   pos += 2;
   size_t used = 0;
   int prefix = snprintf(out, cap, "%s>%s%s:", source, dest, via);
   if (prefix < 0 || (size_t)prefix >= cap) {
      return false;
   }
   used = (size_t)prefix;
   for (; pos < len; pos++) {
      uint8_t c = frame[pos];
      if (c == '\r' || c == '\n') {
         break;
      }
      if (c < 32 || c > 126 || used + 1 >= cap) {
         return false;
      }
      out[used++] = (char)c;
   }
   if (used == (size_t)prefix) {
      return false;
   }
   out[used] = 0;
   return true;
}
