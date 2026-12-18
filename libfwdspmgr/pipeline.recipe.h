// SPDX-License-Identifier: GPL-2.0-only
#ifndef RUSTYRIG_PIPELINE_RECIPE_H
#define RUSTYRIG_PIPELINE_RECIPE_H
/* Host-neutral pipeline description. No GTK, registry or running GStreamer objects: usable by client and server supervisors alike. */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef enum {
   RR_PIPELINE_CAPTURE_MONO,
   RR_PIPELINE_PLAYBACK_STEREO,
   RR_PIPELINE_CAPTURE_STEREO,       /* Native 44.1/48 kHz RX PCM into HQ mixer */
   RR_PIPELINE_PLAYBACK_MULTICHANNEL, /* Native 4/6/8-channel physical output */
   RR_PIPELINE_CAPTURE_NATIVE_MONO   /* Native 44.1/48k mono PCM; graph owns downstream SRC */
} rr_pipeline_endpoint_t;
typedef enum {
   RR_PIPELINE_BACKEND_PULSE = 0,
   RR_PIPELINE_BACKEND_ALSA = 1,
   RR_PIPELINE_BACKEND_COREAUDIO = 2 /* GStreamer osxaudio on macOS */
} rr_pipeline_backend_t;
typedef struct {
   rr_pipeline_endpoint_t endpoint;
   unsigned device_rate_hz;       /* capture-side device hint, playback rate */
   unsigned pcm_rate_hz;          /* Legacy mono=16k; native capture/playback=device rate */
   unsigned channels;             /* Multichannel playback: 4, 6 or 8; ignored otherwise */
   const char *device;            /* Backend-specific device; NULL = default */
   rr_pipeline_backend_t backend; /* Zero-initialized recipes use Pulse */
} rr_pipeline_recipe_t;
/* Return newly allocated launch string (g_free), or NULL on invalid recipe. The generated pipeline is launched exclusively in a fwdsp subprocess. */
char *rr_pipeline_recipe_compile(const rr_pipeline_recipe_t *recipe);
/* Backend-neutral compound page -> GStreamer compiler input.
 * Nodes are plugin instances; links represent explicitly wired PCM pads.
 * Stage one requires one connected, acyclic chain: branching, arbitrary pad
 * maps and mixed domains must not be silently flattened.
 * All strings are borrowed for the duration of compilation. */
typedef struct {
   const char *key;
   const char *value;
} rr_pipeline_property_t;
typedef struct {
   const char *id;       /* stable element identity, not the display label */
   const char *factory;  /* installed GStreamer element factory */
   const rr_pipeline_property_t *properties;
   size_t property_count;
   uint32_t input_rate_hz;  /* 0 means unconstrained */
   uint32_t output_rate_hz; /* 0 means unconstrained */
} rr_pipeline_graph_element_t;
typedef struct {
   unsigned source, target; /* indices in elements[] */
} rr_pipeline_graph_edge_t;
typedef struct {
   const rr_pipeline_graph_element_t *elements;
   size_t element_count;
   const rr_pipeline_graph_edge_t *edges;
   size_t edge_count;
} rr_pipeline_graph_recipe_t;
/* Validates IDs, factories, property values and graph topology. Emits one
 * deterministic gst-launch pipeline, with named elements for DSP inspection.
 * Caller frees result with g_free(). On failure writes a bounded reason. */
char *rr_pipeline_graph_recipe_compile(const rr_pipeline_graph_recipe_t *graph,
                                       char *error, size_t error_capacity);

#endif
