/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/rpc.message.h>
#include <assert.h>
#include <string.h>

static unsigned invoked;
static bool allow(const char *peer,const char *method,void *opaque) {
   (void)opaque;
   return !strcmp(peer,"12345678-1234-4234-9234-123456789abc") &&
      (!strcmp(method,"user.repeater.echo") ||
       !strcmp(method,"user.repeater.bad"));
}
static bool echo(const char *peer,const char *body,size_t bytes,
   char *answer,size_t capacity,void *opaque) {
   (void)opaque;
   assert(!strcmp(peer,"12345678-1234-4234-9234-123456789abc"));
   assert(bytes==5 && !memcmp(body,"hello",5));
   invoked++;
   assert(capacity>=6);
   memcpy(answer,"hello",6);
   return true;
}
static bool bad_output(const char *peer,const char *body,size_t bytes,
   char *answer,size_t capacity,void *opaque) {
   (void)peer;(void)body;(void)bytes;(void)opaque;
   memset(answer,'x',capacity);
   return true;
}
int main(void) {
   rr_rpc_message_t request={.reply=false,
     .correlation="12345678-1234-4234-9234-123456789abc",
     .expires_utc_ms=1798300000000ull,
     .method="user.repeater.set",
     .body="hello|world"};
   char wire[RR_RPC_MAX_WIRE+1u];
   assert(rr_rpc_message_encode(&request,wire));
   rr_rpc_message_t decoded={0};
   assert(rr_rpc_message_decode(wire,strlen(wire),&decoded));
   assert(!decoded.reply && !strcmp(decoded.method,request.method));
   assert(!strcmp(decoded.body,"hello|world"));
   assert(!rr_rpc_message_expired(&decoded,decoded.expires_utc_ms-1));
   assert(rr_rpc_message_expired(&decoded,decoded.expires_utc_ms));
   assert(!rr_rpc_message_decode("RRPC1|Q|bad|123|user.test|x",strlen("RRPC1|Q|bad|123|user.test|x"),&decoded));
   request.reply=true;
   strcpy(request.method,"ok");
   assert(rr_rpc_message_encode(&request,wire));
   assert(rr_rpc_message_decode(wire,strlen(wire),&decoded) && decoded.reply);
   request.reply=false;
   strcpy(request.method,"bad method");
   assert(!rr_rpc_message_encode(&request,wire));
   strcpy(request.method,"user.test");
   memset(request.body,'x',sizeof(request.body)-1);
   request.body[sizeof(request.body)-1]=0;
   assert(!rr_rpc_message_encode(&request,wire));

   rr_rpc_dispatcher_t dispatcher;
   rr_rpc_dispatcher_init(&dispatcher,allow,NULL);
   assert(rr_rpc_dispatcher_register(&dispatcher,"user.repeater.echo",echo,NULL));
   assert(!rr_rpc_dispatcher_register(&dispatcher,"user.repeater.echo",echo,NULL));
   assert(!rr_rpc_dispatcher_register(&dispatcher,"bad method",echo,NULL));
   assert(rr_rpc_dispatcher_register(&dispatcher,"user.repeater.bad",bad_output,NULL));
   strcpy(request.method,"user.repeater.echo");
   strcpy(request.body,"hello");
   request.reply=false;
   request.expires_utc_ms=1798300000000ull;
   assert(rr_rpc_message_encode(&request,wire));
   char response[RR_RPC_MAX_WIRE+1u];
   const uint64_t now=request.expires_utc_ms-1000;
   assert(!rr_rpc_dispatcher_handle(&dispatcher,
      "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa",wire,strlen(wire),now,response));
   assert(!response[0] && !invoked);
   assert(rr_rpc_dispatcher_handle(&dispatcher,
      "12345678-1234-4234-9234-123456789abc",wire,strlen(wire),now,response));
   assert(invoked==1);
   assert(rr_rpc_message_decode(response,strlen(response),&decoded));
   assert(decoded.reply && !strcmp(decoded.method,"ok") &&
      !strcmp(decoded.body,"hello"));
   assert(!rr_rpc_dispatcher_handle(&dispatcher,
      "12345678-1234-4234-9234-123456789abc",wire,strlen(wire),now,response));
   assert(!response[0] && invoked==1);
   assert(!rr_rpc_dispatcher_handle(&dispatcher,
      "12345678-1234-4234-9234-123456789abc",wire,strlen(wire),
      request.expires_utc_ms,response));
   assert(!rr_rpc_dispatcher_handle(&dispatcher,
      "12345678-1234-4234-9234-123456789abc",wire,strlen(wire),
      request.expires_utc_ms-61000,response));
   strcpy(request.method,"user.repeater.bad");
   assert(rr_rpc_message_encode(&request,wire));
   assert(!rr_rpc_dispatcher_handle(&dispatcher,
      "12345678-1234-4234-9234-123456789abc",wire,strlen(wire),now,response));
   assert(!response[0]);
   return 0;
}
