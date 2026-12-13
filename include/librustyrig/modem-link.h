// SPDX-License-Identifier: GPL-2.0-only
#ifndef RUSTYRIG_MODEM_LINK_H
#define RUSTYRIG_MODEM_LINK_H
/* Packet/TNC layer above the existing modem worker FD 0/1/3/4/5 ABI.
 * No hardware, network or sound-card ownership is granted by this API.
 * Compatible with isolated GPLv3/external workers through IPC.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <librustyrig/kiss.h>

#define RR_MODEM_LINK_MAX_PACKET (RR_KISS_GENERIC_MAX_FRAME - 1u)
#define RR_MODEM_LINK_KISS_DATA 0u
#define RR_MODEM_LINK_STATUS_MAX 96u

typedef enum {
   RR_MODEM_LINK_DOWN,
   RR_MODEM_LINK_IDLE,
   RR_MODEM_LINK_CONNECTING,
   RR_MODEM_LINK_CONNECTED,
   RR_MODEM_LINK_DRAINING,
   RR_MODEM_LINK_ERROR
} rr_modem_link_phase_t;

/* Observable data-link state. Status is telemetry from the modem, NEVER a
 * permission grant. SNR is in tenths of a dB and may be unknown until set. */
typedef struct {
   rr_modem_link_phase_t phase;
   int snr_tenths;
   uint32_t rate_bps, buffered_bytes, tx_request_ms;
   bool snr_known, tx_requested;
   uint64_t accepted, rejected;
} rr_modem_link_status_t;
void rr_modem_link_status_init(rr_modem_link_status_t *status);
/* One bounded ASCII record from control FD3:
 *   LINK STATE DOWN|IDLE|CONNECTING|CONNECTED|DRAINING|ERROR
 *   LINK SNR <signed_tenths_db>
 *   LINK RATE <bits_per_second>
 *   LINK BUFFER <queued_bytes>
 *   LINK TX_REQUEST <milliseconds>  (request only; cannot key)
 *   LINK TX_DONE
 * Exact grammar; invalid, oversized or malformed records are rejected.
 */
bool rr_modem_link_status_feed(rr_modem_link_status_t *status,
    const char *record,size_t length);

/* FD3 can arrive fragmented or coalesced on byte-stream transports.
 * The host owns one instance per worker. Oversized records are discarded
 * through the next newline, never interpreted as truncated commands.
 * On worker restart/EOF, reset this buffer and status together.
 */
typedef struct {
   char line[RR_MODEM_LINK_STATUS_MAX+1u];
   size_t used;
   bool discarding;
   uint64_t discarded;
} rr_modem_link_status_stream_t;
void rr_modem_link_status_stream_init(rr_modem_link_status_stream_t *stream);
void rr_modem_link_status_stream_feed(rr_modem_link_status_stream_t *stream,
    rr_modem_link_status_t *status,const char *bytes,size_t length);

/* ALL fields default to false. Even a transmit-capable upstream modem has
 * no authority until the host explicitly grants every relevant condition.
 * 'ptt_confirmed' is the actual rig/server PTT echo, not the request.
 * 'radio_tx_active' requires the authoritative current TX media selection.
 */
typedef struct {
   bool engine_tx_reviewed;
   bool operator_enabled;
   bool audio_tx_wired;
   bool ptt_wired;
   bool lease_owned;
   bool ptt_confirmed;
   bool radio_tx_active;
} rr_modem_link_authority_t;

/* Request, packet handoff, and PCM output are three DISTINCT gates.
 * The server/radio remains the final authority on every PTT request. */
bool rr_modem_link_ptt_request_ok(const rr_modem_link_authority_t *authority);
bool rr_modem_link_packet_tx_ok(const rr_modem_link_authority_t *authority);
bool rr_modem_link_pcm_tx_ok(const rr_modem_link_authority_t *authority);

/* Generic KISS packet transport; unlike APRS, frames are opaque (AX.25,
 * Reticulum and other protocols must never be interpreted as APRS).
 * Only KISS DATA command 0 is admitted; control commands are rejected.
 * Port is the KISS high nibble 0..15.
 */
typedef void (*rr_modem_link_rx_fn)(void *user,uint8_t port,
                                    const uint8_t *payload,size_t length);
typedef struct {
   rr_kiss_decoder_t kiss;
   uint64_t received, rejected_commands;
   rr_modem_link_phase_t phase;
} rr_modem_link_parser_t;
void rr_modem_link_parser_init(rr_modem_link_parser_t *parser);
void rr_modem_link_parser_feed(rr_modem_link_parser_t *parser,
    const uint8_t *bytes,size_t length,rr_modem_link_rx_fn callback,void *user);

/* Returns 0 on denied TX, malformed packet, or insufficient output space.
 * The caller must first obtain a PTT lease from the host. No decoded
 * network packet or modem status message may grant its own TX permission.
 */
size_t rr_modem_link_kiss_encode_tx(const rr_modem_link_authority_t *authority,
    uint8_t port,const uint8_t *packet,size_t length,
    uint8_t *out,size_t capacity);
#endif
