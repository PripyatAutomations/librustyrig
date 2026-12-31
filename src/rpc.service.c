/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/rpc.service.h>
#include <glib.h>
#include <string.h>
typedef struct {
   rr_rpc_service_authorize_fn authorize;
   rr_rpc_service_handler_fn handler;
   void *user;
} entry_t;
/* A retry must not execute a state-changing service twice. Keep bounded
 * request/reply snapshots per authenticated peer and correlation ID. */
enum { RR_RPC_REPLAY_LIMIT=128 };
typedef struct {
   uint64_t expires_utc_ms;
   char request[RR_RPC_MAX_WIRE+1u];
   char reply[RR_RPC_MAX_WIRE+1u];
} replay_t;
struct rr_rpc_service_registry { GHashTable *entries, *replays; };
static gboolean replay_expired(gpointer key,gpointer value,gpointer now_ptr) {
   (void)key;
   return ((replay_t *)value)->expires_utc_ms<=*(const uint64_t *)now_ptr;
}
rr_rpc_service_registry_t *rr_rpc_service_registry_new(void) {
   rr_rpc_service_registry_t *r=g_new0(rr_rpc_service_registry_t,1);
   if(!r)return NULL;
   r->entries=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,g_free);
   r->replays=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,g_free);
   if(!r->entries || !r->replays) {
      if(r->entries)g_hash_table_destroy(r->entries);
      if(r->replays)g_hash_table_destroy(r->replays);
      g_free(r);
      return NULL;
   }
   return r;
}
void rr_rpc_service_registry_free(rr_rpc_service_registry_t *r) {
   if(!r)return;
   g_hash_table_destroy(r->entries);
   g_hash_table_destroy(r->replays);
   g_free(r);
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
   if(!r || !name || !g_hash_table_remove(r->entries,name))return false;
   /* Never replay a response from a removed implementation if a service
    * with the same method name is registered again. */
   g_hash_table_remove_all(r->replays);
   return true;
}
bool rr_rpc_service_has_method(const rr_rpc_service_registry_t *r,
      const char *method) {
   if(!r || !method)return false;
   /* A caller may pass an untrusted in-memory request; bound the lookup
    * before g_hash_table_contains hashes the NUL-terminated method. */
   const size_t length=strnlen(method,RR_RPC_MAX_METHOD+1u);
   if(!length || length>RR_RPC_MAX_METHOD)return false;
   return g_hash_table_contains(r->entries,method);
}
bool rr_rpc_service_dispatch(rr_rpc_service_registry_t *r,
      const char *origin,const rr_rpc_message_t *request,
      uint64_t now,char wire[RR_RPC_MAX_WIRE+1u]) {
   if(wire)wire[0]=0;
   if(!r || !origin || !g_uuid_string_is_valid(origin) ||
      !request || request->reply || !wire ||
      rr_rpc_message_expired(request,now) ||
      request->expires_utc_ms-now>60000u)return false;
   /* Validate the bounded method string before hashing/looking it up:
    * a malformed in-memory message need not be NUL terminated. */
   char check[RR_RPC_MAX_WIRE+1u];
   if(!rr_rpc_message_encode(request,check))return false;
   entry_t *e=g_hash_table_lookup(r->entries,request->method);
   if(!e)return false;
   /* Check the exact original wire, not just the UUID: reusing an ID for
    * different arguments is an error, not permission to run another call.
    * A retry of an authorized call gets the identical original reply. */
   g_hash_table_foreach_remove(r->replays,replay_expired,&now);
   char key[80];
   g_snprintf(key,sizeof(key),"%s|%s",origin,request->correlation);
   /* UUID spelling may differ between a configured peer and an incoming
    * authenticated origin. Treat uppercase/lowercase UUIDs identically. */
   for(size_t i=0;key[i];i++)key[i]=g_ascii_tolower(key[i]);
   replay_t *cached=g_hash_table_lookup(r->replays,key);
   if(cached) {
      if(strcmp(cached->request,check) ||
         !e->authorize(origin,request->method,e->user))return false;
      g_strlcpy(wire,cached->reply,RR_RPC_MAX_WIRE+1u);
      return true;
   }
   /* Fail closed *before* invoking any handler if its reply cannot be
    * remembered. A retry after an uncached side effect is unsafe. */
   if(g_hash_table_size(r->replays)>=RR_RPC_REPLAY_LIMIT)return false;
   replay_t *record=g_new0(replay_t,1);
   if(!record)return false;
   rr_rpc_message_t *reply=g_new0(rr_rpc_message_t,1);
   if(!reply){g_free(record);return false;}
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
   if(encoded) {
      record->expires_utc_ms=request->expires_utc_ms;
      g_strlcpy(record->request,check,sizeof(record->request));
      g_strlcpy(record->reply,wire,sizeof(record->reply));
      g_hash_table_insert(r->replays,g_strdup(key),record);
   } else g_free(record);
   g_free(reply);
   return encoded;
}
