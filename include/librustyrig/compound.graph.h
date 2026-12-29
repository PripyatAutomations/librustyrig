// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_COMPOUND_GRAPH_H
#define LIBRUSTYRIG_COMPOUND_GRAPH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Headless, backend-typed compound graph model. A definition is reusable;
 * each instance has its own stable runtime path. Interface bindings form the
 * virtual glue blocks of the child schematic. Ordinary Graph compounds
 * flatten into their parent; GStreamer/GNU Radio compounds are opaque
 * subprocess hosts whose only externally visible endpoints are public pins.
 * Actual worker launch and authorization belong to a separate host manager. */
typedef struct rr_compound_graph rr_compound_graph_t;
typedef struct rr_compound_catalog rr_compound_catalog_t;
typedef struct rr_compound_plan rr_compound_plan_t;
/* A page is one execution domain. Graph pages can host a subprocess
 * compound through its public interface only; neither Gst nor GR primitives
 * are legal on ordinary routing pages. GSTREAMER pages accept both native Gst
 * elements and LV2 elements resolved to Gst factories, in one worker graph.
 * LV2 pages execute in their own native rrlv2dsp subprocess using Lilv;
 * this is a distinct execution domain, not a legacy compatibility mode. */
typedef enum {
   RR_COMPOUND_PAGE_GRAPH = 0,
   RR_COMPOUND_PAGE_GSTREAMER = 1,
   RR_COMPOUND_PAGE_GNURADIO = 2,
   RR_COMPOUND_PAGE_LV2 = 3
} rr_compound_page_type_t;
rr_compound_page_type_t rr_compound_graph_page_type(const rr_compound_graph_t *graph);
/* Changing page type is permitted only while its contents are compatible. */
bool rr_compound_graph_set_page_type(rr_compound_graph_t *graph,
                                     rr_compound_page_type_t type);


#define RR_COMPOUND_NAME_MAX 96
#define RR_COMPOUND_PATH_MAX 384
#define RR_COMPOUND_MAX_DEPTH 16

typedef struct {
   char path[RR_COMPOUND_PATH_MAX]; /* instance-qualified, never a display label */
   char plugin_id[160];
   char provider[64];             /* e.g. rr-core, gr, lv2 */
   unsigned island;               /* maximal connected same-provider component */
   rr_compound_page_type_t page_type; /* native domain or opaque worker kind */
   uint64_t definition_revision;     /* 0 for ordinary primitives */
} rr_compound_plan_node_t;

typedef struct {
   char source[RR_COMPOUND_PATH_MAX], output[RR_COMPOUND_NAME_MAX];
   char target[RR_COMPOUND_PATH_MAX], input[RR_COMPOUND_NAME_MAX];
   uint32_t signal_type, rate_hz; /* 0 rate means unconstrained */
} rr_compound_plan_wire_t;
/* Fully resolved native/opaque-host socket contracts. A one-block IC has
 * no internal cable to infer its clock from, so every declared pin must be
 * carried into the execution plan. Paths are qualified per placement. */
typedef struct {
   char path[RR_COMPOUND_PATH_MAX], pin[RR_COMPOUND_NAME_MAX];
   uint32_t signal_type,rate_hz;
   bool output,allow_mix;
} rr_compound_plan_port_t;

rr_compound_graph_t *rr_compound_graph_new(void);
void rr_compound_graph_free(rr_compound_graph_t *graph);
/* Clone a definition before publishing under a new ID (Make Independent Copy).
 * Published definitions remain catalog-owned; edited copies are caller-owned. */
rr_compound_graph_t *rr_compound_graph_clone(const rr_compound_graph_t *graph);
/* The exact launch text from an imported codec.rx / codec.tx configuration
 * is retained as an audit/reference snapshot. It is NEVER executed by the
 * IC runtime, which only accepts validated explicit graph cables. A source
 * text snapshot is not equivalent to graph activation or live IO binding. */
#define RR_COMPOUND_GST_STREAM 9u /* opaque GStreamer stream, not raw PCM */
bool rr_compound_graph_import_source_set(rr_compound_graph_t *graph,
   const char *launch);
const char *rr_compound_graph_import_source(const rr_compound_graph_t *graph);


typedef struct {
   const char *instance_id, *plugin_id, *provider, *definition_id;
   bool compound;
   double x, y;
   const char *label; /* per-placement override, not the definition title */
} rr_compound_node_view_t;
typedef struct {
   const char *id;
   uint32_t signal_type, rate_hz;
   bool output, allow_mix;
} rr_compound_interface_view_t;
typedef struct {
   const char *source, *output, *target, *input;
} rr_compound_wire_view_t;
typedef struct {
   const char *node_id, *port_id;
   uint32_t signal_type, rate_hz;
   bool output, allow_mix;
} rr_compound_port_view_t;
typedef struct {
   const char *external_id, *node_id, *port_id;
   uint32_t signal_type, rate_hz;
   bool output, allow_mix;
} rr_compound_binding_view_t;
/* Borrowed, read-only inventory for the shared editor. Each definition
 * has ONE INSIDE master connector. Its public input/output pins are views
 * of interface_count/interface_at; the connector is not a runtime node. */
size_t rr_compound_graph_node_count(const rr_compound_graph_t *graph);
bool rr_compound_graph_node_at(const rr_compound_graph_t *graph, size_t i,
   rr_compound_node_view_t *view);
bool rr_compound_graph_set_position(rr_compound_graph_t *graph,
   const char *instance, double x, double y);
size_t rr_compound_graph_interface_count(const rr_compound_graph_t *graph);
bool rr_compound_graph_interface_at(const rr_compound_graph_t *graph, size_t i,
   rr_compound_interface_view_t *view);
size_t rr_compound_graph_port_count(const rr_compound_graph_t *graph);
bool rr_compound_graph_port_at(const rr_compound_graph_t *graph, size_t i,
   rr_compound_port_view_t *view);
size_t rr_compound_graph_binding_count(const rr_compound_graph_t *graph);
bool rr_compound_graph_binding_at(const rr_compound_graph_t *graph, size_t i,
   rr_compound_binding_view_t *view);
size_t rr_compound_graph_wire_count(const rr_compound_graph_t *graph);
bool rr_compound_graph_wire_at(const rr_compound_graph_t *graph, size_t i,
   rr_compound_wire_view_t *view);

/* Instance IDs must be unique within the containing graph. A primitive
 * declares its ports locally; a compound inherits its published interface.
 * No implicit conversions, PTT grants or hidden connections occur. */
bool rr_compound_graph_add_native(rr_compound_graph_t *graph,
   const char *instance, const char *plugin_id, const char *provider);
bool rr_compound_graph_add_instance(rr_compound_graph_t *graph,
   const char *instance, const char *definition_id);
/* Retarget an instance to a separately published (independent) definition.
 * The parent must be revalidated and revisioned before activation. */
bool rr_compound_graph_retarget_instance(rr_compound_graph_t *graph,
   const char *instance, const char *definition_id);
/* Set the face label on this placement alone. Empty removes the override. */
bool rr_compound_graph_set_instance_label(rr_compound_graph_t *graph,
   const char *instance, const char *label);
/* Delete one placement and its incident typed wires. Refuses removal
 * when a published inside binding/property still targets the instance. */
bool rr_compound_graph_remove_instance(rr_compound_graph_t *graph,
   const char *instance);
/* Produce a fully validated new catalog with placements of definition_id
 * removed from every other page (and their cables), then retire the
 * definition itself. The source catalog is never mutated. */
char *rr_compound_catalog_unplace_and_remove(
   const rr_compound_catalog_t *catalog,const char *definition_id,
   size_t *instances_removed,size_t *wires_removed,
   char *error,size_t error_capacity);
bool rr_compound_graph_add_port(rr_compound_graph_t *graph,
   const char *native_instance, const char *port_id,
   uint32_t signal_type, uint32_t rate_hz, bool output, bool allow_mix);
/* Change an existing typed input's explicit fan-in policy without
 * deleting its stable socket. Disallow disabling fan-in while more than
 * one producer is wired. Combining semantics belong to the chosen
 * signal executor, never to an implicit type conversion. */
bool rr_compound_graph_set_input_mix(rr_compound_graph_t *graph,
   const char *instance,const char *port_id,bool allow_mix);
bool rr_compound_graph_connect(rr_compound_graph_t *graph,
   const rr_compound_catalog_t *catalog,
   const char *source, const char *output, const char *target, const char *input);
/* Remove precisely one public or native typed cable, without altering pins. */
bool rr_compound_graph_disconnect(rr_compound_graph_t *graph,
   const char *source, const char *output, const char *target, const char *input);

/* Input bindings may fan out to several child inputs. Each output has one
 * producer. Stable public port IDs survive pin order/label changes. */
bool rr_compound_graph_expose(rr_compound_graph_t *graph,
   const rr_compound_catalog_t *catalog, const char *external_port,
   bool output, const char *internal_node, const char *internal_port);

/* Called from the INSIDE IC interface editor, never from an outside
 * instance. Unexpose only the specified native binding; a shared input
 * may have several bindings, in which case its public pin remains until
 * the last binding is removed. The caller must publish a new validated
 * catalog revision before activating the changed definition. */
bool rr_compound_graph_unexpose(rr_compound_graph_t *graph,
   const char *external_port, bool output,
   const char *internal_node, const char *internal_port);

/* A promoted property is a forwarding alias, not a duplicate property
 * value or schema. Ask the ultimate provider for its typed descriptor.
 * Specialized LV2/GStreamer/GNU Radio pages may expose controls on their
 * own native provider nodes; the worker host must bind these aliases to the
 * corresponding instance-private controls. No worker is launched here. */
/* Borrowed control alias mapping for one INSIDE definition. Workers use
 * this with rr_compound_resolve_property() on each placed IC to address
 * instance-private native controls. No plugin state is shared here. */
typedef struct {
   const char *external_id, *node_id, *property_id;
} rr_compound_property_view_t;
size_t rr_compound_graph_property_count(const rr_compound_graph_t *graph);
bool rr_compound_graph_property_at(const rr_compound_graph_t *graph,
   size_t index, rr_compound_property_view_t *view);
bool rr_compound_graph_expose_property(rr_compound_graph_t *graph,
   const char *external_property, const char *internal_node,
   const char *internal_property);
bool rr_compound_resolve_property(const rr_compound_catalog_t *catalog,
   const rr_compound_graph_t *parent, const char *instance,
   const char *property, char *native_path, size_t path_capacity,
   char *native_property, size_t property_capacity);

rr_compound_catalog_t *rr_compound_catalog_new(void);
/* Versioned, plain-text GKeyFile serialization for client databases and
 * server revisioned routing documents. Parsing is atomic and validates all
 * referenced definitions and typed connections, regardless of ordering.
 * The caller owns the string and must free it with text_free(). */
char *rr_compound_catalog_format(const rr_compound_catalog_t *catalog);
rr_compound_catalog_t *rr_compound_catalog_parse(const char *text,
   char *error, size_t error_capacity);
void rr_compound_catalog_text_free(char *text);
size_t rr_compound_catalog_definition_count(const rr_compound_catalog_t *catalog);
const char *rr_compound_catalog_definition_at(
   const rr_compound_catalog_t *catalog, size_t index);

void rr_compound_catalog_free(rr_compound_catalog_t *catalog);
/* Takes ownership of graph ONLY on success. Existing definitions may be
 * replaced by a strictly newer revision; instances reference stable IDs.
 * Validation rejects missing dependencies, recursion and bad interfaces.
 * Activation of running graph remains a separate, authorized transaction. */
bool rr_compound_catalog_publish(rr_compound_catalog_t *catalog,
   const char *definition_id, uint64_t revision, rr_compound_graph_t *graph,
   char *error, size_t error_capacity);
/* Change one OUTSIDE placement's display label without modifying the
 * reusable definition, other instances, pin IDs or typed wiring. */
char *rr_compound_catalog_set_placement_label(
   const char *serialized,const char *owner_definition,
   const char *instance_id,const char *label,
   char *error,size_t error_capacity);
/* Shared, transactional inside-connector edit for GTK, TUI and server.
 * Only the matched binding is removed; publishing verifies all dependent
 * outside ICs before returning a replacement catalog text. */
char *rr_compound_catalog_unexpose_binding(
   const char *serialized,const char *definition_id,
   const char *external_port,bool output,
   const char *inside_node,const char *inside_port,
   char *error,size_t error_capacity);
/* A nonempty private schematic cannot be discarded during conversion
 * unless the host has explicitly migrated its contents to another page.
 * Includes opaque imported launch provenance as well as native objects. */
bool rr_compound_catalog_definition_has_contents(
   const rr_compound_catalog_t *catalog,const char *definition_id);
/* Retire an unreferenced reusable definition. Refuse removal if any
 * other published definition still has an instance of it. */
bool rr_compound_catalog_remove(rr_compound_catalog_t *catalog,
   const char *definition_id);
/* Borrowed graph; open it as the compound's internal schematic page. */
const rr_compound_graph_t *rr_compound_catalog_graph(
   const rr_compound_catalog_t *catalog, const char *definition_id);
uint64_t rr_compound_catalog_revision(const rr_compound_catalog_t *catalog,
   const char *definition_id);

/* Flattening is read-only and deterministic. The plan contains only native
 * nodes and direct typed wires, with compound boundaries resolved. Adjacent
 * same-provider nodes share an island across any compound nesting. The host
 * must still authorize every sink, enforce backend capabilities and activate
 * the plan transactionally; compilation never starts hardware/PTT/workers. */
/* Atomically turn selected nodes into a reusable definition and replace
 * them with one instance. Crossing wires become typed virtual glue ports;
 * unselected nodes/wires are preserved. The original graph and catalog
 * remain untouched on any failure. Existing exposed parent interfaces
 * involving selected nodes are not collapsed implicitly. The caller owns
 * *graph and may replace it with the returned new graph on success. */
bool rr_compound_graph_collapse_selection(rr_compound_catalog_t *catalog,
   rr_compound_graph_t **graph, const char *const *selected, size_t count,
   const char *definition_id, const char *instance_id, uint64_t revision,
   char *error, size_t error_capacity);

rr_compound_plan_t *rr_compound_plan_build(const rr_compound_catalog_t *catalog,
   const rr_compound_graph_t *root, char *error, size_t error_capacity);
/* Deep owned snapshot of a published immutable execution plan. No borrowed
 * catalog/graph pointers survive into the result; safe for a host to stage
 * workers while another thread publishes a new graph generation.
 * Publication still requires a separate version-checked transaction. */
rr_compound_plan_t *rr_compound_plan_clone(const rr_compound_plan_t *plan);
void rr_compound_plan_free(rr_compound_plan_t *plan);
/* Compile private nodes of a specialized definition for its own subprocess.
 * Ordinary graph pages are not executable worker plans. The parent plan
 * contains only the opaque host, never these private node identities. */
rr_compound_plan_t *rr_compound_subprocess_plan_build(
   const rr_compound_catalog_t *catalog, const char *definition,
   char *error, size_t capacity);
size_t rr_compound_plan_node_count(const rr_compound_plan_t *plan);
size_t rr_compound_plan_wire_count(const rr_compound_plan_t *plan);
size_t rr_compound_plan_port_count(const rr_compound_plan_t *plan);
const rr_compound_plan_port_t *rr_compound_plan_port(
   const rr_compound_plan_t *plan,size_t index);
/* Resolve one single-clock PCM primitive from explicitly declared port
 * rates and its incident typed wires. Never guess 48 kHz or manufacture
 * an SRC. RATE_UNKNOWN means AUTO has no fixed clock source yet; CONFLICT
 * means the node has incompatible fixed-rate obligations. This function
 * intentionally does not traverse through another processor/resampler. */
typedef enum {
   RR_COMPOUND_CLOCK_UNSUPPORTED=0,
   RR_COMPOUND_CLOCK_UNKNOWN=1,
   RR_COMPOUND_CLOCK_RESOLVED=2,
   RR_COMPOUND_CLOCK_CONFLICT=3
} rr_compound_clock_status_t;
rr_compound_clock_status_t rr_compound_plan_pcm_clock(
   const rr_compound_plan_t *plan,const char *path,uint32_t *rate_hz);
size_t rr_compound_plan_island_count(const rr_compound_plan_t *plan);
const rr_compound_plan_node_t *rr_compound_plan_node(const rr_compound_plan_t *plan, size_t index);
const rr_compound_plan_wire_t *rr_compound_plan_wire(const rr_compound_plan_t *plan, size_t index);

/* Generate a portable GStreamer pipeline for a typed page/compound plan,
 * including Gst-hosted LV2 elements whose plugin IDs are lv2:<gst-factory>.
 * Raw LV2 URIs are rejected: the fwdsp registry must resolve them first.
 * Factories and pads are explicit; no implicit links or converters.
 * Pure compilation: does not instantiate GStreamer, open hardware or start
 * an fwdsp worker. The destination host must revalidate its plugin catalog.
 * The returned string is g_free()-owned. */
char *rr_gst_pipeline_generate(const rr_compound_plan_t *plan,
   char *error, size_t capacity);
/* Resolve a compiled native node's instance-relative path to the exact
 * element name emitted by rr_gst_pipeline_generate (e.g. effect -> rrn1).
 * The worker owns the per-placement plan and must revalidate its factories.
 * Returns false for missing/ambiguous paths or undersized output buffers.
 * Does not instantiate or expose any element across an IC boundary. */
bool rr_gst_pipeline_element_name(const rr_compound_plan_t *plan,
   const char *node_path, char *name, size_t capacity);

#endif
