/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LIBRUSTYRIG_RPC_MESSAGE_H
#define LIBRUSTYRIG_RPC_MESSAGE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* Transport-neutral, bounded, UTF-8 RPC control envelope.
 * RRPC1|Q/R|UUID|expiry_utc_ms|method_or_status|payload
 * 'method' is an advertised, independently authorized service name.
 * For replies, method_or_status is "ok" or "error".
 * UUID is a caller-generated random RFC 4122 correlation ID.
 * This codec NEVER dispatches a method or grants permissions. */
#define RR_RPC_MAX_WIRE 4096u
#define RR_RPC_MAX_METHOD 64u
typedef struct {
   bool reply;
   char correlation[37];
   uint64_t expires_utc_ms;
   char method[RR_RPC_MAX_METHOD+1u];
   char body[RR_RPC_MAX_WIRE+1u];
} rr_rpc_message_t;
bool rr_rpc_message_encode(const rr_rpc_message_t *message,
                           char output[RR_RPC_MAX_WIRE+1u]);
bool rr_rpc_message_decode(const char *input, size_t length,
                           rr_rpc_message_t *message);
bool rr_rpc_message_expired(const rr_rpc_message_t *message,uint64_t utc_ms);
/* Optional host-owned dispatcher for a previously authenticated mesh
 * sender. No service is enabled by default. The host calls this from its
 * control/event thread, NEVER from PCM callbacks. Each invocation must pass
 * the sender identity established by TLS/mesh authentication, not message
 * content. Service registration does not create a network listener. */
#define RR_RPC_MAX_SERVICES 32u
#define RR_RPC_REPLAY_SLOTS 64u
#define RR_RPC_MAX_LIFETIME_MS 60000u
typedef bool (*rr_rpc_authorize_fn)(const char *authenticated_peer,
   const char *method,void *host_context);
typedef bool (*rr_rpc_service_fn)(const char *authenticated_peer,
   const char *request,size_t request_length,char *reply,
   size_t reply_capacity,void *service_context);
typedef struct {
   char name[RR_RPC_MAX_METHOD+1u];
   rr_rpc_service_fn handler;
   void *context;
} rr_rpc_service_entry_t;
typedef struct {
   char peer[37], correlation[37];
   uint64_t expires_utc_ms;
} rr_rpc_replay_entry_t;
typedef struct {
   rr_rpc_service_entry_t services[RR_RPC_MAX_SERVICES];
   unsigned service_count;
   rr_rpc_replay_entry_t recent[RR_RPC_REPLAY_SLOTS];
   rr_rpc_authorize_fn authorize;
   void *host_context;
} rr_rpc_dispatcher_t;
void rr_rpc_dispatcher_init(rr_rpc_dispatcher_t *dispatcher,
   rr_rpc_authorize_fn authorize,void *host_context);
bool rr_rpc_dispatcher_register(rr_rpc_dispatcher_t *dispatcher,
   const char *method,rr_rpc_service_fn handler,void *service_context);
/* Returns false (reply empty) for untrusted/expired/unauthorized/duplicate
 * input, unknown services, invalid handler outputs or clock anomalies.
 * A validated authorized handler failure produces an "error" reply.
 * All inputs are bounded; the handler reply is a UTF-8 text payload.
 * Only this dispatcher instance's replay cache is maintained. Hosts must
 * serialize access; the bounded cache fails closed when full and is not
 * durable across restarts. Avoid non-idempotent remote actions until the host
 * provides persistent replay protection. */
bool rr_rpc_dispatcher_handle(rr_rpc_dispatcher_t *dispatcher,
   const char *authenticated_peer,const char *wire,size_t wire_length,
   uint64_t now_utc_ms,char reply[RR_RPC_MAX_WIRE+1u]);
#endif
