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
   /* Malformed frames do not partially overwrite an already decoded
    * request (important when graph subscribers retain correlation state). */
   rr_rpc_message_t unchanged={0};
   strcpy(unchanged.method,"sentinel");
   const char *bad_frames[]={
      "RRPC2|Q|12345678-1234-4234-9234-123456789abc|100|user.echo|x",
      "RRPC1|X|12345678-1234-4234-9234-123456789abc|100|user.echo|x",
      "RRPC1|Q|12345678-1234-4234-9234-123456789abc|0|user.echo|x",
      "RRPC1|Q|12345678-1234-4234-9234-123456789abc|18446744073709551616|user.echo|x",
      "RRPC1|R|12345678-1234-4234-9234-123456789abc|100|user.echo|x",
      "RRPC1|Q|12345678-1234-4234-9234-123456789abc|100|bad method|x"
   };
   for(size_t i=0;i<sizeof(bad_frames)/sizeof(bad_frames[0]);i++) {
      assert(!rr_rpc_message_decode(bad_frames[i],strlen(bad_frames[i]),&unchanged));
      assert(!strcmp(unchanged.method,"sentinel"));
   }
   char embedded_nul[]=
      "RRPC1|Q|12345678-1234-4234-9234-123456789abc|100|user.echo|x";
   size_t wirelen=strlen(embedded_nul);
   embedded_nul[wirelen-1]=0;
   assert(!rr_rpc_message_decode(embedded_nul,wirelen,&unchanged));
   assert(!strcmp(unchanged.method,"sentinel"));
   return 0;
}
