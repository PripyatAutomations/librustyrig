/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LIBRUSTYRIG_RPC_SERVICE_H
#define LIBRUSTYRIG_RPC_SERVICE_H
#include <librustyrig/rpc.message.h>
/* Control-thread registry. Network origin verification MUST happen before
 * dispatch; registrations never grant mesh trust. This registry also caches
 * up to 128 authenticated-origin/correlation replies until request expiry.
 * Identical retries replay that reply without invoking the service again;
 * changed payloads with a reused correlation ID fail closed. If the cache
 * fills, new requests are rejected before handler invocation.
 * This is process-local replay protection, NOT durable exactly-once delivery
 * across restarts; side-effecting services still need idempotent commands. */
typedef struct rr_rpc_service_registry rr_rpc_service_registry_t;
typedef bool (*rr_rpc_service_authorize_fn)(const char *origin,
                         const char *method,void *user);
/* Handlers must be quick/nonblocking and explicitly bounded. Long jobs
 * should enqueue local tasks and return a job ID, not stall this thread. */
typedef bool (*rr_rpc_service_handler_fn)(const char *origin,
             const char *method,const char *request,
             char *reply,size_t capacity,void *user);
rr_rpc_service_registry_t *rr_rpc_service_registry_new(void);
void rr_rpc_service_registry_free(rr_rpc_service_registry_t *registry);
bool rr_rpc_service_register(rr_rpc_service_registry_t *registry,
      const char *method,rr_rpc_service_authorize_fn authorize,
      rr_rpc_service_handler_fn handler,void *user);
bool rr_rpc_service_unregister(rr_rpc_service_registry_t *registry,
      const char *method);
/* Read-only registry lookup; a registered method must never fall back to
 * the generic script event bus merely because dispatch failed. */
bool rr_rpc_service_has_method(const rr_rpc_service_registry_t *registry,
      const char *method);
/* false = no registered method or invalid/expired request (including an
 * expiry more than 60 seconds ahead of utc_ms); no response generated.
 * true = explicitly registered method handled (reply says ok/error).
 * Never interpret a remote method as local script text. */
bool rr_rpc_service_dispatch(rr_rpc_service_registry_t *registry,
      const char *authenticated_origin,const rr_rpc_message_t *request,
      uint64_t utc_ms,char wire_reply[RR_RPC_MAX_WIRE+1u]);
#endif
