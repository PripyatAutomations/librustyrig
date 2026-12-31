/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/rpc.service.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <glib.h>
static unsigned echo_calls;
static bool allow(const char *origin,const char *method,void *user) {
   (void)method;(void)user;
   /* Authenticated node UUIDs are case-insensitive identifiers. */
   return !g_ascii_strcasecmp(origin,"12345678-1234-4234-9234-123456789abc");
}
static bool echo(const char *origin,const char *method,const char *in,
                 char *out,size_t cap,void *user) {
   (void)origin;(void)method;(void)user;
   echo_calls++;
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
   assert(rr_rpc_service_has_method(r,"user.echo"));
   assert(!rr_rpc_service_has_method(r,"user.missing"));
   assert(!rr_rpc_service_has_method(NULL,"user.echo"));
   char unterminated[RR_RPC_MAX_METHOD+1u];
   memset(unterminated,'x',sizeof(unterminated));
   assert(!rr_rpc_service_has_method(r,unterminated));
   assert(!rr_rpc_service_register(r,"user.echo",allow,echo,NULL));
   assert(!rr_rpc_service_register(r,"bad method",allow,echo,NULL));
   rr_rpc_message_t req={.reply=false,.expires_utc_ms=9999,
     .correlation="bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
     .method="user.echo",.body="ping"};
   char wire[RR_RPC_MAX_WIRE+1u];
   rr_rpc_message_t result={0};
   /* A direct service caller must not bypass the server admission TTL
    * bound or reserve long-lived replay slots. */
   rr_rpc_message_t far_future=req;
   far_future.expires_utc_ms=61001;
   assert(!rr_rpc_service_dispatch(r,peer,&far_future,1000,wire));
   assert(!wire[0] && echo_calls==0);
   far_future.expires_utc_ms=61000;
   assert(rr_rpc_service_dispatch(r,peer,&far_future,1000,wire));
   assert(echo_calls==1);
   /* Recreate the registry so this boundary case cannot affect the
    * ordinary replay tests below. */
   rr_rpc_service_registry_free(r);
   r=rr_rpc_service_registry_new();
   assert(r && rr_rpc_service_register(r,"user.echo",allow,echo,NULL));
   echo_calls=0;
   rr_rpc_message_t malformed=req;
   memset(malformed.method,'x',sizeof(malformed.method));
   assert(!rr_rpc_service_dispatch(r,peer,&malformed,1000,wire));
   assert(!wire[0]);
   assert(rr_rpc_service_dispatch(r,peer,&req,1000,wire));
   assert(rr_rpc_message_decode(wire,strlen(wire),&result));
   assert(result.reply && !strcmp(result.method,"ok"));
   assert(!strcmp(result.body,"echo:ping") && echo_calls==1);
   char original_reply[RR_RPC_MAX_WIRE+1u];
   strcpy(original_reply,wire);
   assert(rr_rpc_service_dispatch(r,peer,&req,1000,wire));
   assert(!strcmp(wire,original_reply) && echo_calls==1);
   /* Case differences in the authenticated UUID cannot bypass dedup. */
   assert(rr_rpc_service_dispatch(r,
      "12345678-1234-4234-9234-123456789ABC",&req,1000,wire));
   assert(echo_calls==1);
   rr_rpc_message_t collision=req;
   strcpy(collision.body,"different action");
   assert(!rr_rpc_service_dispatch(r,peer,&collision,1000,wire));
   assert(!wire[0] && echo_calls==1);
   assert(rr_rpc_service_register(r,"user.large",allow,large_reply,NULL));
   strcpy(req.method,"user.large");
   strcpy(req.correlation,"cccccccc-cccc-4ccc-8ccc-cccccccccccc");
   assert(rr_rpc_service_dispatch(r,peer,&req,1000,wire));
   assert(rr_rpc_message_decode(wire,strlen(wire),&result));
   assert(result.reply && !strcmp(result.method,"error"));
   assert(!strcmp(result.body,"response-too-large"));
   /* Reusing a correlation ID for another method is rejected too. */
   strcpy(req.method,"user.echo");
   assert(rr_rpc_service_dispatch(r,bad,&req,1000,wire));
   assert(rr_rpc_message_decode(wire,strlen(wire),&result));
   assert(!strcmp(result.method,"error"));
   assert(!strcmp(result.body,"permission-denied"));
   assert(!rr_rpc_service_dispatch(r,peer,&req,9999,wire));
   assert(rr_rpc_service_unregister(r,"user.echo"));
   assert(!rr_rpc_service_has_method(r,"user.echo"));
   assert(!rr_rpc_service_dispatch(r,peer,&req,1000,wire));
   assert(rr_rpc_service_register(r,"user.echo",allow,echo,NULL));
   strcpy(req.correlation,"bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb");
   assert(rr_rpc_service_dispatch(r,peer,&req,1000,wire));
   assert(echo_calls==2); /* Fresh handler call, not stale cached reply. */
   rr_rpc_service_registry_free(r);

   /* At capacity, fail closed before invoking a handler. After expiry,
    * the cache can accept a fresh operation without retaining stale IDs. */
   r=rr_rpc_service_registry_new();
   assert(r && rr_rpc_service_register(r,"user.echo",allow,echo,NULL));
   rr_rpc_message_t bounded={.reply=false,.expires_utc_ms=6000,
      .method="user.echo",.body="once"};
   unsigned baseline=echo_calls;
   for(unsigned i=0;i<128u;i++) {
      snprintf(bounded.correlation,sizeof(bounded.correlation),
         "00000000-0000-4000-8000-%012u",i);
      assert(rr_rpc_service_dispatch(r,peer,&bounded,1000,wire));
   }
   assert(echo_calls==baseline+128u);
   strcpy(bounded.correlation,"00000000-0000-4000-8000-000000000128");
   assert(!rr_rpc_service_dispatch(r,peer,&bounded,1000,wire));
   assert(!wire[0] && echo_calls==baseline+128u);
   bounded.expires_utc_ms=12000;
   assert(rr_rpc_service_dispatch(r,peer,&bounded,6001,wire));
   assert(echo_calls==baseline+129u);
   rr_rpc_service_registry_free(r);
   return 0;
}
