// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_FWDSP_COMPOUND_RECIPE_H
#define RR_FWDSP_COMPOUND_RECIPE_H
/* One canonical, host-independent GStreamer IC recipe compiler.
 * The client and server use the identical element/pad/caps validation.
 * Resolved LV2 element factories share the same Gst execution chain.
 * This conservative worker adapter currently supports only linear mono
 * S16LE chains; arbitrary branching/taps use the separate typed graph plan
 * until an explicit multi-pad runtime adapter is implemented.
 * No PTT grant, graph cable, or hardware device is created. */
#include <glib.h>
#include <string.h>
#include <librustyrig/compound.graph.h>
#include <libfwdspmgr/pipeline.recipe.h>

static inline char *rr_pipeline_compound_gst_compile(const rr_compound_catalog_t *catalog,
                                   const char *definition,
                                   unsigned *rate_out,
                                   char *reason,size_t capacity) {
   const rr_compound_graph_t *graph=rr_compound_catalog_graph(catalog,definition);
   if(!graph || (rr_compound_graph_page_type(graph)!=RR_COMPOUND_PAGE_GSTREAMER &&
                 rr_compound_graph_page_type(graph)!=RR_COMPOUND_PAGE_LV2))
      return NULL;
   const size_t count=rr_compound_graph_node_count(graph);
   const size_t wires=rr_compound_graph_wire_count(graph);
   if(!count || count>128 || wires>=128) return NULL;
   rr_compound_interface_view_t input={0},output={0};
   unsigned inputs=0,outputs=0,rate=0;
   for(size_t i=0;i<rr_compound_graph_interface_count(graph);i++) {
      rr_compound_interface_view_t p={0};
      if(!rr_compound_graph_interface_at(graph,i,&p) || p.signal_type!=3)
         return NULL;
      if (p.output) {
         output=p;
         outputs++;
      }
      else {
         input=p;
         inputs++;
      }
   }
   if(inputs!=1 || outputs!=1 || (input.rate_hz && output.rate_hz &&
      input.rate_hz!=output.rate_hz)) return NULL;
   if(input.rate_hz) rate=input.rate_hz;
   else if(output.rate_hz) rate=output.rate_hz;
   /* AUTO must be resolved from a real connected clock before starting
    * the worker. Never silently select 16 kHz or 48 kHz. */
   if(rate!=16000 && rate!=44100 && rate!=48000) {
      if(reason && capacity)
         g_strlcpy(reason,"GStreamer: unresolved or unsupported IC PCM clock",capacity);
      return NULL;
   }
   rr_pipeline_graph_element_t elements[128]={0};
   rr_pipeline_graph_edge_t edges[128]={0};
   rr_compound_node_view_t nodes[128]={0};
   for(size_t i=0;i<count;i++) {
      if(!rr_compound_graph_node_at(graph,i,&nodes[i]) ||
         nodes[i].compound || !nodes[i].plugin_id || !nodes[i].provider)
         return NULL;
      const gboolean gst=!strcmp(nodes[i].provider,"gst") &&
         g_str_has_prefix(nodes[i].plugin_id,"gst:");
      const gboolean lv2=!strcmp(nodes[i].provider,"lv2") &&
         g_str_has_prefix(nodes[i].plugin_id,"lv2:");
      /* Legacy LV2 pages may contain only LV2 plugins. A GStreamer
       * page can mix both providers, but the worker still validates every
       * resolved factory against its own installed registry. */
      if((!gst && !lv2) ||
         (rr_compound_graph_page_type(graph)==RR_COMPOUND_PAGE_LV2 && !lv2))
         return NULL;
      elements[i]=(rr_pipeline_graph_element_t){
         .id=nodes[i].instance_id,
         .factory=nodes[i].plugin_id+4,
         .input_rate_hz=rate,.output_rate_hz=rate
      };
   }
   for(size_t i=0;i<wires;i++) {
      rr_compound_wire_view_t wire={0};
      if(!rr_compound_graph_wire_at(graph,i,&wire)) return NULL;
      /* The linear recipe uses implicit standard src/sink pads. Do not
       * silently compile a different pad than the schematic specifies. */
      if(strcmp(wire.output,"src") || strcmp(wire.input,"sink")) return NULL;
      size_t from=count,to=count;
      for(size_t j=0;j<count;j++) {
         if(!strcmp(nodes[j].instance_id,wire.source)) from=j;
         if(!strcmp(nodes[j].instance_id,wire.target)) to=j;
      }
      if(from==count || to==count) return NULL;
      /* The linear launcher names only implicit src/sink pads. Verify that
       * they are actual PCM endpoints with the correct direction/clock;
       * an identically named CV or message pin is not an audio pad. */
      gboolean source_ok=FALSE,target_ok=FALSE;
      for(size_t k=0;k<rr_compound_graph_port_count(graph);k++) {
         rr_compound_port_view_t port={0};
         if(!rr_compound_graph_port_at(graph,k,&port) ||
            port.signal_type!=3 ||
            (port.rate_hz && port.rate_hz!=rate)) continue;
         if(port.output && !strcmp(port.node_id,wire.source) &&
            !strcmp(port.port_id,wire.output)) source_ok=TRUE;
         if(!port.output && !strcmp(port.node_id,wire.target) &&
            !strcmp(port.port_id,wire.input)) target_ok=TRUE;
      }
      if(!source_ok || !target_ok) {
         if(reason && capacity)
            g_strlcpy(reason,"GStreamer: incompatible or undeclared PCM link",capacity);
         return NULL;
      }
      edges[i]=(rr_pipeline_graph_edge_t){.source=(unsigned)from,
                                           .target=(unsigned)to};
   }
   /* The external A/B trunk ports must terminate at the actual first
    * and last elements. Otherwise a pipeline could start successfully
    * while silently ignoring its public IC pins. */
   unsigned indegree[128]={0},outdegree[128]={0};
   for(size_t i=0;i<wires;i++) {
      indegree[edges[i].target]++;
      outdegree[edges[i].source]++;
   }
   size_t first=count,last=count;
   for(size_t i=0;i<count;i++) {
      if(!indegree[i]) {
         if(first!=count) return NULL;
         first=i;
      }
      if(!outdegree[i]) {
         if(last!=count) return NULL;
         last=i;
      }
   }
   if(first==count || last==count ||
      rr_compound_graph_binding_count(graph)!=2) return NULL;
   gboolean input_bound=FALSE,output_bound=FALSE;
   for(size_t i=0;i<rr_compound_graph_binding_count(graph);i++) {
      rr_compound_binding_view_t binding={0};
      if(!rr_compound_graph_binding_at(graph,i,&binding)) return NULL;
      if(!strcmp(binding.external_id,input.id) && !binding.output &&
         !strcmp(binding.node_id,nodes[first].instance_id) &&
         !strcmp(binding.port_id,"sink"))
         input_bound=TRUE;
      else if(!strcmp(binding.external_id,output.id) && binding.output &&
         !strcmp(binding.node_id,nodes[last].instance_id) &&
         !strcmp(binding.port_id,"src"))
         output_bound=TRUE;
      else return NULL;
   }
   if(!input_bound || !output_bound) return NULL;
   rr_pipeline_graph_recipe_t recipe={
      .elements=elements,.element_count=count,.edges=edges,.edge_count=wires
   };
   char *chain=rr_pipeline_graph_recipe_compile(&recipe,reason,capacity);
   if(!chain) return NULL;
   /* Appsrc/appsink are private to the isolated child; graph inputs and
    * outputs are deliberately NOT connected until boundary wires activate. */
   char *pipeline=g_strdup_printf(
      "appsrc name=processor-src is-live=true format=time do-timestamp=true "
      "caps=audio/x-raw,format=S16LE,rate=%u,channels=1,layout=interleaved ! "
      "queue max-size-buffers=8 max-size-time=100000000 leaky=downstream ! "
      "%s ! audio/x-raw,format=S16LE,rate=%u,channels=1,layout=interleaved ! "
      "appsink name=processor-sink sync=false max-buffers=8 drop=true",
      rate,chain,rate);
   g_free(chain);
   if(rate_out) *rate_out=rate;
   return pipeline;
}

#endif
