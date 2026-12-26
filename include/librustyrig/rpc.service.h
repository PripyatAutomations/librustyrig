/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LIBRUSTYRIG_RPC_SERVICE_H
#define LIBRUSTYRIG_RPC_SERVICE_H
#include <librustyrig/rpc.message.h>
/* Control-thread registry. Network verification and request deduplication
 * MUST happen before dispatch; registrations never grant mesh trust. */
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
/* false = no registered method or invalid request; no response generated.
 * true = explicitly registered method handled (reply says ok/error).
 * Never interpret a remote method as local script text. */
bool rr_rpc_service_dispatch(rr_rpc_service_registry_t *registry,
      const char *authenticated_origin,const rr_rpc_message_t *request,
      uint64_t utc_ms,char wire_reply[RR_RPC_MAX_WIRE+1u]);
#endif
