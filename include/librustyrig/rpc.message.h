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
#endif
