// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_COMPOUND_GRAPH_H
#define LIBRUSTYRIG_COMPOUND_GRAPH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Logical hierarchy only: no GTK, backend, worker or security policy.
 * A definition is a reusable subgraph; an instance has its own runtime path.
 * Interface bindings are the two virtual glue blocks on the child schematic.
 * They do not create an executable node or force a subprocess boundary. */
typedef struct rr_compound_graph rr_compound_graph_t;
typedef struct rr_compound_catalog rr_compound_catalog_t;
typedef struct rr_compound_plan rr_compound_plan_t;

#define RR_COMPOUND_NAME_MAX 96
#define RR_COMPOUND_PATH_MAX 384
#define RR_COMPOUND_MAX_DEPTH 16

typedef struct {
   char path[RR_COMPOUND_PATH_MAX]; /* instance-qualified, never a display label */
   char plugin_id[160];
   char provider[64];             /* e.g. rr-core, gr, lv2 */
   unsigned island;               /* maximal connected same-provider component */
} rr_compound_plan_node_t;

typedef struct {
   char source[RR_COMPOUND_PATH_MAX], output[RR_COMPOUND_NAME_MAX];
   char target[RR_COMPOUND_PATH_MAX], input[RR_COMPOUND_NAME_MAX];
   uint32_t signal_type, rate_hz; /* 0 rate means unconstrained */
} rr_compound_plan_wire_t;

rr_compound_graph_t *rr_compound_graph_new(void);
void rr_compound_graph_free(rr_compound_graph_t *graph);

/* Instance IDs must be unique within the containing graph. A primitive
 * declares its ports locally; a compound inherits its published interface.
 * No implicit conversions, PTT grants or hidden connections occur. */
bool rr_compound_graph_add_native(rr_compound_graph_t *graph,
   const char *instance, const char *plugin_id, const char *provider);
bool rr_compound_graph_add_instance(rr_compound_graph_t *graph,
   const char *instance, const char *definition_id);
bool rr_compound_graph_add_port(rr_compound_graph_t *graph,
   const char *native_instance, const char *port_id,
   uint32_t signal_type, uint32_t rate_hz, bool output, bool allow_mix);
bool rr_compound_graph_connect(rr_compound_graph_t *graph,
   const rr_compound_catalog_t *catalog,
   const char *source, const char *output, const char *target, const char *input);

/* Input bindings may fan out to several child inputs. Each output has one
 * producer. Stable public port IDs survive pin order/label changes. */
bool rr_compound_graph_expose(rr_compound_graph_t *graph,
   const rr_compound_catalog_t *catalog, const char *external_port,
   bool output, const char *internal_node, const char *internal_port);

/* A promoted property is a forwarding alias, not a duplicate property
 * value or schema. Ask the ultimate provider for its typed descriptor. */
bool rr_compound_graph_expose_property(rr_compound_graph_t *graph,
   const char *external_property, const char *internal_node,
   const char *internal_property);
bool rr_compound_resolve_property(const rr_compound_catalog_t *catalog,
   const rr_compound_graph_t *parent, const char *instance,
   const char *property, char *native_path, size_t path_capacity,
   char *native_property, size_t property_capacity);

rr_compound_catalog_t *rr_compound_catalog_new(void);
void rr_compound_catalog_free(rr_compound_catalog_t *catalog);
/* Takes ownership of graph ONLY on success. Existing definitions may be
 * replaced by a strictly newer revision; instances reference stable IDs.
 * Validation rejects missing dependencies, recursion and bad interfaces.
 * Activation of running graph remains a separate, authorized transaction. */
bool rr_compound_catalog_publish(rr_compound_catalog_t *catalog,
   const char *definition_id, uint64_t revision, rr_compound_graph_t *graph,
   char *error, size_t error_capacity);
uint64_t rr_compound_catalog_revision(const rr_compound_catalog_t *catalog,
   const char *definition_id);

/* Flattening is read-only and deterministic. The plan contains only native
 * nodes and direct typed wires, with compound boundaries resolved. Adjacent
 * same-provider nodes share an island across any compound nesting. The host
 * must still authorize every sink, enforce backend capabilities and activate
 * the plan transactionally; compilation never starts hardware/PTT/workers. */
rr_compound_plan_t *rr_compound_plan_build(const rr_compound_catalog_t *catalog,
   const rr_compound_graph_t *root, char *error, size_t error_capacity);
void rr_compound_plan_free(rr_compound_plan_t *plan);
size_t rr_compound_plan_node_count(const rr_compound_plan_t *plan);
size_t rr_compound_plan_wire_count(const rr_compound_plan_t *plan);
size_t rr_compound_plan_island_count(const rr_compound_plan_t *plan);
const rr_compound_plan_node_t *rr_compound_plan_node(const rr_compound_plan_t *plan, size_t index);
const rr_compound_plan_wire_t *rr_compound_plan_wire(const rr_compound_plan_t *plan, size_t index);

#endif
