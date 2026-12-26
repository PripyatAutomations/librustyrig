/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/rpc.message.h>
#include <assert.h>
#include <string.h>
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
   assert(!rr_rpc_message_decode(wire,strlen(wire)-1,&decoded) ||
          !strcmp(decoded.body,"hello|worl"));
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
   return 0;
}
