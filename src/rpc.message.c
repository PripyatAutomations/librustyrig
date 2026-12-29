/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/rpc.message.h>
#include <glib.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
static bool token(const char *s,size_t min,size_t max) {
   size_t n=s?strlen(s):0;
   if(n<min || n>max)return false;
   for(size_t i=0;i<n;i++)
      if(!g_ascii_isalnum(s[i]) && s[i]!='.' && s[i]!='_' && s[i]!='-')
         return false;
   return true;
}
static bool valid(const rr_rpc_message_t *m) {
   if(!m || !memchr(m->correlation,0,sizeof(m->correlation)) ||
      !memchr(m->method,0,sizeof(m->method)) ||
      !g_uuid_string_is_valid(m->correlation) ||
      !m->expires_utc_ms || !token(m->method,1,RR_RPC_MAX_METHOD) ||
      (m->reply && strcmp(m->method,"ok") && strcmp(m->method,"error")))
      return false;
   const char *end=memchr(m->body,0,sizeof(m->body));
   return end && g_utf8_validate(m->body,(gssize)(end-m->body),NULL);
}
bool rr_rpc_message_encode(const rr_rpc_message_t *m,
                           char out[RR_RPC_MAX_WIRE+1u]) {
   if(!out)return false;
   out[0]=0;
   if(!valid(m))return false;
   int n=snprintf(out,RR_RPC_MAX_WIRE+1u,"RRPC1|%c|%s|%llu|%s|%s",
                  m->reply?'R':'Q',m->correlation,
                  (unsigned long long)m->expires_utc_ms,m->method,m->body);
   if(n<0 || n>RR_RPC_MAX_WIRE) {out[0]=0;return false;}
   return true;
}
bool rr_rpc_message_decode(const char *input,size_t len,rr_rpc_message_t *m) {
   if(!input || !m || len<10 || len>RR_RPC_MAX_WIRE ||
      memchr(input,0,len) || memcmp(input,"RRPC1|",6))return false;
   rr_rpc_message_t temp={0};
   const char *p=input+6,*end=input+len;
   if(end-p<2 || (p[0]!='Q' && p[0]!='R') || p[1]!='|')return false;
   temp.reply=p[0]=='R';p+=2;
   const char *parts[3];size_t sizes[3];
   for(unsigned i=0;i<3;i++) {
      const char *sep=memchr(p,'|',(size_t)(end-p));
      if(!sep)return false;
      parts[i]=p;sizes[i]=(size_t)(sep-p);p=sep+1;
   }
   if(sizes[0]!=36 || sizes[1]<1 || sizes[1]>20 ||
      sizes[2]<1 || sizes[2]>RR_RPC_MAX_METHOD)
      return false;
   memcpy(temp.correlation,parts[0],sizes[0]);
   char timestamp[21]={0};
   memcpy(timestamp,parts[1],sizes[1]);
   for(size_t i=0;i<sizes[1];i++)
      if(!g_ascii_isdigit(timestamp[i]))return false;
   char *tail=NULL;
   errno=0;
   temp.expires_utc_ms=g_ascii_strtoull(timestamp,&tail,10);
   if(errno==ERANGE || !tail || *tail || !temp.expires_utc_ms)return false;
   memcpy(temp.method,parts[2],sizes[2]);
   size_t body_len=(size_t)(end-p);
   if(body_len>=sizeof(temp.body))return false;
   memcpy(temp.body,p,body_len);
   if(!valid(&temp))return false;
   *m=temp;
   return true;
}
bool rr_rpc_message_expired(const rr_rpc_message_t *m,uint64_t utc_ms) {
   return !m || !m->expires_utc_ms || utc_ms>=m->expires_utc_ms;
}

/* Host-neutral RPC service dispatch. The mesh adapter is responsible for
 * session verification, thread scheduling and carrying the reply to its
 * authenticated destination. Never infer a PTT or worker permission. */
void rr_rpc_dispatcher_init(rr_rpc_dispatcher_t *d,
   rr_rpc_authorize_fn authorize,void *host_context) {
   if(!d)return;
   memset(d,0,sizeof(*d));
   d->authorize=authorize;
   d->host_context=host_context;
}
bool rr_rpc_dispatcher_register(rr_rpc_dispatcher_t *d,
   const char *method,rr_rpc_service_fn handler,void *service_context) {
   if(!d || !handler || !token(method,1,RR_RPC_MAX_METHOD) ||
      !strcmp(method,"ok") || !strcmp(method,"error") ||
      d->service_count>=RR_RPC_MAX_SERVICES) return false;
   for(unsigned i=0;i<d->service_count;i++)
      if(!strcmp(d->services[i].name,method))return false;
   rr_rpc_service_entry_t *e=&d->services[d->service_count++];
   g_strlcpy(e->name,method,sizeof(e->name));
   e->handler=handler;e->context=service_context;
   return true;
}
bool rr_rpc_dispatcher_handle(rr_rpc_dispatcher_t *d,
   const char *peer,const char *wire,size_t length,
   uint64_t now,char reply[RR_RPC_MAX_WIRE+1u]) {
   if(!reply)return false;
   reply[0]=0;
   if(!d || !d->authorize || !peer || !g_uuid_string_is_valid(peer) ||
      !now || !wire || !length || length>RR_RPC_MAX_WIRE)
      return false;
   rr_rpc_message_t request={0};
   if(!rr_rpc_message_decode(wire,length,&request) || request.reply ||
      rr_rpc_message_expired(&request,now) ||
      request.expires_utc_ms-now>RR_RPC_MAX_LIFETIME_MS) return false;
   const rr_rpc_service_entry_t *service=NULL;
   for(unsigned i=0;i<d->service_count;i++)
      if(!strcmp(d->services[i].name,request.method)) {
         service=&d->services[i];break;
      }
   if(!service || !d->authorize(peer,request.method,d->host_context))
      return false;
   /* Replay tracking is per authenticated principal, not user-supplied
    * origin. Reject a duplicate before invoking a side-effecting handler. */
   for(unsigned i=0;i<RR_RPC_REPLAY_SLOTS;i++) {
      const rr_rpc_replay_entry_t *e=&d->recent[i];
      if(e->expires_utc_ms>now &&
         !g_ascii_strcasecmp(e->peer,peer) &&
         !strcmp(e->correlation,request.correlation))
         return false;
   }
   /* Never evict a live replay key: that would permit a previously
    * executed side effect to run again within its expiration window.
    * If all slots are occupied, fail closed until at least one expires. */
   rr_rpc_replay_entry_t *seen=NULL;
   for(unsigned i=0;i<RR_RPC_REPLAY_SLOTS;i++)
      if(d->recent[i].expires_utc_ms<=now) {
         seen=&d->recent[i];break;
      }
   if(!seen)return false;
   g_strlcpy(seen->peer,peer,sizeof(seen->peer));
   g_strlcpy(seen->correlation,request.correlation,sizeof(seen->correlation));
   seen->expires_utc_ms=request.expires_utc_ms;
   char result[RR_RPC_MAX_WIRE+1u]={0};
   bool handled=service->handler(peer,request.body,strlen(request.body),
      result,sizeof(result),service->context);
   /* A buggy handler cannot leak unterminated or invalid text, even when
    * it reports success. Treat such output as an unrecoverable failure. */
   const char *end=memchr(result,0,sizeof(result));
   if(!end || !g_utf8_validate(result,(gssize)(end-result),NULL))
      return false;
   rr_rpc_message_t response={0};
   response.reply=true;
   g_strlcpy(response.correlation,request.correlation,
      sizeof(response.correlation));
   response.expires_utc_ms=request.expires_utc_ms;
   g_strlcpy(response.method,handled?"ok":"error",
      sizeof(response.method));
   g_strlcpy(response.body,result,sizeof(response.body));
   return rr_rpc_message_encode(&response,reply);
}
