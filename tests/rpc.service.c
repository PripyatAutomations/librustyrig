/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/rpc.service.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
static bool allow(const char *origin,const char *method,void *user) {
   (void)method;(void)user;
   return !strcmp(origin,"12345678-1234-4234-9234-123456789abc");
}
static bool echo(const char *origin,const char *method,const char *in,
                 char *out,size_t cap,void *user) {
   (void)origin;(void)method;(void)user;
   return snprintf(out,cap,"echo:%s",in)>0;
}
/* A service may produce valid UTF-8 larger than the RPC reply body.
 * Never acknowledge truncated data as a successful response. */
static bool large_reply(const char *origin,const char *method,const char *in,
                        char *out,size_t cap,void *user) {
   (void)origin;(void)method;(void)in;(void)user;
   if(cap<2)return false;
   memset(out,'a',cap-1u);
   out[cap-1u]=0;
   return true;
}
int main(void) {
   const char *peer="12345678-1234-4234-9234-123456789abc";
   const char *bad="aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
   rr_rpc_service_registry_t *r=rr_rpc_service_registry_new();
   assert(r);
   assert(rr_rpc_service_register(r,"user.echo",allow,echo,NULL));
   assert(!rr_rpc_service_register(r,"user.echo",allow,echo,NULL));
   assert(!rr_rpc_service_register(r,"bad method",allow,echo,NULL));
   rr_rpc_message_t req={.reply=false,.expires_utc_ms=9999,
     .correlation="bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
     .method="user.echo",.body="ping"};
   char wire[RR_RPC_MAX_WIRE+1u];
   rr_rpc_message_t result={0};
   rr_rpc_message_t malformed=req;
   memset(malformed.method,'x',sizeof(malformed.method));
   assert(!rr_rpc_service_dispatch(r,peer,&malformed,1000,wire));
   assert(!wire[0]);
   assert(rr_rpc_service_dispatch(r,peer,&req,1000,wire));
   assert(rr_rpc_message_decode(wire,strlen(wire),&result));
   assert(result.reply && !strcmp(result.method,"ok"));
   assert(!strcmp(result.body,"echo:ping"));
   assert(rr_rpc_service_register(r,"user.large",allow,large_reply,NULL));
   strcpy(req.method,"user.large");
   assert(rr_rpc_service_dispatch(r,peer,&req,1000,wire));
   assert(rr_rpc_message_decode(wire,strlen(wire),&result));
   assert(result.reply && !strcmp(result.method,"error"));
   assert(!strcmp(result.body,"response-too-large"));
   strcpy(req.method,"user.echo");
   assert(rr_rpc_service_dispatch(r,bad,&req,1000,wire));
   assert(rr_rpc_message_decode(wire,strlen(wire),&result));
   assert(!strcmp(result.method,"error"));
   assert(!strcmp(result.body,"permission-denied"));
   assert(!rr_rpc_service_dispatch(r,peer,&req,9999,wire));
   assert(rr_rpc_service_unregister(r,"user.echo"));
   assert(!rr_rpc_service_dispatch(r,peer,&req,1000,wire));
   rr_rpc_service_registry_free(r);
   return 0;
}
