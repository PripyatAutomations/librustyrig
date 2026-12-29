/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/rpc.service.h>
#include <glib.h>
#include <string.h>
typedef struct {
   rr_rpc_service_authorize_fn authorize;
   rr_rpc_service_handler_fn handler;
   void *user;
} entry_t;
struct rr_rpc_service_registry { GHashTable *entries; };
rr_rpc_service_registry_t *rr_rpc_service_registry_new(void) {
   rr_rpc_service_registry_t *r=g_new0(rr_rpc_service_registry_t,1);
   if(!r)return NULL;
   r->entries=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,g_free);
   if(!r->entries){g_free(r);return NULL;}
   return r;
}
void rr_rpc_service_registry_free(rr_rpc_service_registry_t *r) {
   if(!r)return;
   g_hash_table_destroy(r->entries);g_free(r);
}
bool rr_rpc_service_register(rr_rpc_service_registry_t *r,
      const char *name,rr_rpc_service_authorize_fn auth,
      rr_rpc_service_handler_fn handler,void *user) {
   if(!r || !name || !handler || !auth || !*name ||
      strlen(name)>RR_RPC_MAX_METHOD ||
      g_hash_table_size(r->entries)>=64u ||
      g_hash_table_contains(r->entries,name))return false;
   for(const char *p=name;*p;p++)
      if(!g_ascii_isalnum(*p) && *p!='.' && *p!='-' && *p!='_')
         return false;
   entry_t *e=g_new0(entry_t,1);
   if(!e)return false;
   e->authorize=auth;e->handler=handler;e->user=user;
   g_hash_table_insert(r->entries,g_strdup(name),e);
   return true;
}
bool rr_rpc_service_unregister(rr_rpc_service_registry_t *r,const char *name) {
   return r && name && g_hash_table_remove(r->entries,name);
}
bool rr_rpc_service_dispatch(rr_rpc_service_registry_t *r,
      const char *origin,const rr_rpc_message_t *request,
      uint64_t now,char wire[RR_RPC_MAX_WIRE+1u]) {
   if(wire)wire[0]=0;
   if(!r || !origin || !g_uuid_string_is_valid(origin) ||
      !request || request->reply || !wire ||
      rr_rpc_message_expired(request,now))return false;
   /* Validate the bounded method string before hashing/looking it up:
    * a malformed in-memory message need not be NUL terminated. */
   char check[RR_RPC_MAX_WIRE+1u];
   if(!rr_rpc_message_encode(request,check))return false;
   entry_t *e=g_hash_table_lookup(r->entries,request->method);
   if(!e)return false;
   rr_rpc_message_t *reply=g_new0(rr_rpc_message_t,1);
   if(!reply)return false;
   reply->reply=true;
   g_strlcpy(reply->correlation,request->correlation,sizeof(reply->correlation));
   reply->expires_utc_ms=request->expires_utc_ms;
   bool authorized=e->authorize(origin,request->method,e->user);
   bool success=false, response_too_large=false;
   if(authorized) {
      /* Reserve envelope overhead; a valid reply always fits. */
      char data[RR_RPC_MAX_WIRE+1u]={0};
      success=e->handler(origin,request->method,request->body,
                         data,sizeof(data),e->user);
      const char *end=success?memchr(data,0,sizeof(data)):NULL;
      if(end && g_utf8_validate(data,(gssize)(end-data),NULL)) {
         const size_t length=(size_t)(end-data);
         if(length<sizeof(reply->body))
            memcpy(reply->body,data,length+1u);
         else { success=false;response_too_large=true; }
      } else success=false;
   }
   g_strlcpy(reply->method,success?"ok":"error",sizeof(reply->method));
   if(!success)
      g_strlcpy(reply->body,!authorized?"permission-denied":
                response_too_large?"response-too-large":"service-failed",
                sizeof(reply->body));
   bool encoded=rr_rpc_message_encode(reply,wire);
   if(!encoded && success) {
      g_strlcpy(reply->method,"error",sizeof(reply->method));
      g_strlcpy(reply->body,"response-too-large",sizeof(reply->body));
      encoded=rr_rpc_message_encode(reply,wire);
   }
   g_free(reply);
   return encoded;
}
