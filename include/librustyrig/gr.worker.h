// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_GR_WORKER_H
#define LIBRUSTYRIG_GR_WORKER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <librustyrig/compound.graph.h>

/* Host/rrgnuradio control-plane protocol v1. Integers are LE on the wire;
 * never memcpy native structs across the worker boundary. Samples use
 * separate DATA frames. This API neither spawns a worker nor authorizes TX. */
#define RR_GR_WIRE_VERSION 1u
#define RR_GR_WIRE_HEADER_BYTES 32u
#define RR_GR_WIRE_MAX_PAYLOAD (4u * 1024u * 1024u)
#define RR_GR_DATA_DISCONTINUITY 1u
typedef enum {
   RR_GR_HELLO = 1, RR_GR_CAPABILITIES, RR_GR_PREPARE,
   RR_GR_PREPARED, RR_GR_ACTIVATE, RR_GR_STOP, RR_GR_DATA,
   RR_GR_STATUS, RR_GR_ERROR, RR_GR_HEARTBEAT
} rr_gr_message_t;
typedef struct {
   uint8_t kind, flags;
   uint32_t island, length;
   uint64_t sequence;
   uint32_t signal_type, rate_hz;
} rr_gr_frame_t;
bool rr_gr_frame_encode(uint8_t dst[RR_GR_WIRE_HEADER_BYTES],
                        const rr_gr_frame_t *frame);
bool rr_gr_frame_decode(rr_gr_frame_t *frame, const uint8_t *src, size_t size);

/* Extract exactly one maximal GNU Radio provider island from an already
 * validated, flattened compound plan. Non-GR nodes remain host-owned;
 * crossing edges become explicitly typed ingress/egress bindings.
 * This is a control-plane inventory, not an activated flowgraph. */
#define RR_GR_ISLAND_MAX_NODES 256u
#define RR_GR_ISLAND_MAX_WIRES 4096u
typedef struct rr_gr_island rr_gr_island_t;
typedef struct {
   char path[RR_COMPOUND_PATH_MAX], plugin_id[160];
} rr_gr_island_node_t;
typedef struct {
   rr_compound_plan_wire_t wire;
} rr_gr_island_wire_t;
typedef struct {
   char internal_path[RR_COMPOUND_PATH_MAX];
   char internal_port[RR_COMPOUND_NAME_MAX];
   char external_path[RR_COMPOUND_PATH_MAX];
   char external_port[RR_COMPOUND_NAME_MAX];
   uint32_t signal_type, rate_hz;
   bool input; /* outside -> island; false is island -> outside */
} rr_gr_island_boundary_t;

/* PREPARE manifest v1: bounded LE binary inventory of one island.
 * Each name is length-prefixed UTF-8/ASCII text without an embedded NUL;
 * readers MUST validate the complete buffer before instantiating plugins.
 * Worker capability/permission checks remain separate from decoding. */
#define RR_GR_MANIFEST_VERSION 1u
size_t rr_gr_island_manifest_size(const rr_gr_island_t *island);
bool rr_gr_island_manifest_encode(const rr_gr_island_t *island,
                                 uint8_t *payload, size_t capacity);
rr_gr_island_t *rr_gr_island_manifest_decode(const uint8_t *payload,
   size_t length, char *error, size_t error_capacity);

rr_gr_island_t *rr_gr_island_extract(const rr_compound_plan_t *plan,
   unsigned island, char *error, size_t error_capacity);
void rr_gr_island_free(rr_gr_island_t *island);
unsigned rr_gr_island_id(const rr_gr_island_t *island);
size_t rr_gr_island_node_count(const rr_gr_island_t *island);
size_t rr_gr_island_wire_count(const rr_gr_island_t *island);
size_t rr_gr_island_boundary_count(const rr_gr_island_t *island);
const rr_gr_island_node_t *rr_gr_island_node(const rr_gr_island_t *island, size_t n);
const rr_gr_island_wire_t *rr_gr_island_wire(const rr_gr_island_t *island, size_t n);
const rr_gr_island_boundary_t *rr_gr_island_boundary(const rr_gr_island_t *island, size_t n);
#endif
