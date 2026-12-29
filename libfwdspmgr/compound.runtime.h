// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_FWDSP_COMPOUND_RUNTIME_H
#define RR_FWDSP_COMPOUND_RUNTIME_H
/* Explicit, instance-scoped bridge from one validated IC definition to
 * the existing native-clock fwdsp processor. No GTK or Gst linkage here.
 * The graph owner controls authorization, wires, state changes and TX/PTT. */
#include <libfwdspmgr/compound.recipe.h>
#include <libfwdspmgr/lv2.recipe.h>
#include <libfwdspmgr/fwdsp-mgr.h>
#include <librustyrig/compound.graph.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

typedef struct {
   char processor[64];           /* full proc.* identity; unique per placement */
   char definition[RR_COMPOUND_NAME_MAX];
   unsigned pcm_rate_hz;
   uint64_t definition_revision;
   bool started;
} rr_compound_fwdsp_instance_t;

/* Must be invoked on the supervisor/reactor thread, never the PCM callback.
 * No implicit clock selection or restart of an already active instance.
 * The caller must first authorize the compiled routing transaction. */
static inline bool rr_compound_fwdsp_start(rr_compound_fwdsp_instance_t *instance,
   const rr_compound_catalog_t *catalog, const char *definition,
   const char *processor, fwdsp_processor_output_cb output, void *user,
   char *reason, size_t capacity) {
   if (reason && capacity) *reason=0;
   if (!instance || instance->started || !catalog || !definition ||
       !*definition || strlen(definition)>=sizeof(instance->definition) ||
       !processor || strncmp(processor,"proc.",5) ||
       !processor[5] || strlen(processor)>=sizeof(instance->processor) ||
       !output) return false;
   /* The worker manager owns all IO; non-processor namespaces are rejected. */
   for (const unsigned char *p=(const unsigned char *)processor+5;*p;p++)
      if (!g_ascii_isalnum(*p) && *p!='.' && *p!='_' && *p!='-')
         return false;
   const uint64_t revision=rr_compound_catalog_revision(catalog,definition);
   if (!revision) return false;
   const rr_compound_graph_t *graph=rr_compound_catalog_graph(catalog,definition);
   if(!graph)return false;
   const bool native_lv2=
      rr_compound_graph_page_type(graph)==RR_COMPOUND_PAGE_LV2;
   unsigned rate=0;
   char *pipeline=native_lv2?
      rr_pipeline_compound_lv2_compile(catalog,definition,
                                      &rate,reason,capacity):
      rr_pipeline_compound_gst_compile(catalog,definition,
                                      &rate,reason,capacity);
   if (!pipeline) return false;
   if (strlen(pipeline)>=1024) {
      if (reason && capacity)
         g_strlcpy(reason,"IC pipeline exceeds fwdsp worker command limit",capacity);
      g_free(pipeline);
      return false;
   }
   const bool started=native_lv2?
      fwdsp_lv2_processor_start(processor,pipeline,output,user):
      fwdsp_audio_native_processor_start(processor,pipeline,output,user);
   g_free(pipeline);
   if (!started) {
      if (reason && capacity)
         g_strlcpy(reason,"fwdsp rejected IC worker startup",capacity);
      return false;
   }
   *instance=(rr_compound_fwdsp_instance_t){0};
   snprintf(instance->processor,sizeof(instance->processor),"%s",processor);
   snprintf(instance->definition,sizeof(instance->definition),"%s",definition);
   instance->pcm_rate_hz=rate;
   instance->definition_revision=revision;
   instance->started=true;
   return true;
}

static inline bool rr_compound_fwdsp_ready(const rr_compound_fwdsp_instance_t *instance) {
   return instance && instance->started &&
      fwdsp_audio_native_processor_ready(instance->processor);
}

/* Frame I/O is only allowed after the worker has acknowledged PLAYING.
 * A graph-specific caller still owns buffering, clock and fanout policy. */
static inline bool rr_compound_fwdsp_write(const rr_compound_fwdsp_instance_t *instance,
                                           const void *pcm,size_t bytes) {
   return rr_compound_fwdsp_ready(instance) && pcm && bytes &&
          fwdsp_processor_write(instance->processor,pcm,bytes);
}

/* Public IC property -> named instance-private Gst element.
 * The conservative worker recipe emits stable native instance IDs as names,
 * whereas rr_gst_pipeline_generate uses rrnN. Do not mix their namespaces.
 * Only published aliases can reach fwdsp's typed property setter. */
static inline bool rr_compound_fwdsp_set_property(
   const rr_compound_fwdsp_instance_t *instance,
   const rr_compound_catalog_t *catalog,const char *public_property,
   double value) {
   if (!rr_compound_fwdsp_ready(instance) || !catalog || !public_property ||
       !isfinite(value)) return false;
   const rr_compound_graph_t *definition=rr_compound_catalog_graph(
      catalog,instance->definition);
   if (!definition ||
       rr_compound_catalog_revision(catalog,instance->definition)!=
          instance->definition_revision) return false;
   for (size_t i=0;i<rr_compound_graph_property_count(definition);i++) {
      rr_compound_property_view_t property={0};
      if (!rr_compound_graph_property_at(definition,i,&property) ||
          strcmp(property.external_id,public_property)) continue;
      for(size_t j=0;j<rr_compound_graph_node_count(definition);j++) {
         rr_compound_node_view_t node={0};
         if (rr_compound_graph_node_at(definition,j,&node) &&
             !node.compound &&
             !strcmp(node.instance_id,property.node_id) &&
             node.provider &&
             (!strcmp(node.provider,"gst") || !strcmp(node.provider,"lv2")))
            return fwdsp_processor_set_property(instance->processor,
                       property.node_id,property.property_id,value);
      }
      return false;
   }
   return false;
}

/* Teardown only this placement. The reusable definition is unaffected. */
static inline bool rr_compound_fwdsp_stop(rr_compound_fwdsp_instance_t *instance) {
   if (!instance || !instance->started) return false;
   if (!fwdsp_processor_stop(instance->processor)) return false;
   *instance=(rr_compound_fwdsp_instance_t){0};
   return true;
}
#endif
