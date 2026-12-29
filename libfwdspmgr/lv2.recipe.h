// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_LV2_RECIPE_H
#define RR_LV2_RECIPE_H
/* One native LV2 subprocess per external IC placement. Initial worker
 * contract supports a single mono audio effect at an explicitly resolved
 * clock. The page interface is reusable when chain scheduling is added.
 * Syntax: lv2v1|rate|node-id|percent-encoded-canonical-plugin-URI */
#include <librustyrig/compound.graph.h>
#include <glib.h>
#include <string.h>

static inline char *rr_pipeline_compound_lv2_compile(
    const rr_compound_catalog_t *catalog,const char *definition,
    unsigned *rate_out,char *reason,size_t capacity) {
   if(reason && capacity)*reason=0;
   const rr_compound_graph_t *graph=
      rr_compound_catalog_graph(catalog,definition);
   if(!graph || rr_compound_graph_page_type(graph)!=RR_COMPOUND_PAGE_LV2 ||
      rr_compound_graph_node_count(graph)!=1 ||
      rr_compound_graph_wire_count(graph)!=0 ||
      rr_compound_graph_binding_count(graph)!=2) {
      if(reason && capacity)
         g_strlcpy(reason,"LV2: initial native worker requires one effect and two boundary pins",capacity);
      return NULL;
   }
   rr_compound_node_view_t node={0};
   if(!rr_compound_graph_node_at(graph,0,&node) || node.compound ||
      !node.provider || strcmp(node.provider,"lv2") ||
      !node.plugin_id || !g_str_has_prefix(node.plugin_id,"lv2:") ||
      !node.plugin_id[4] || !node.instance_id) return NULL;
   for(const unsigned char *p=(const unsigned char *)node.instance_id;*p;p++)
      if(!g_ascii_isalnum(*p) && *p!='_' && *p!='-') return NULL;

   unsigned rate=0,inputs=0,outputs=0;
   for(size_t i=0;i<rr_compound_graph_interface_count(graph);i++) {
      rr_compound_interface_view_t v={0};
      if(!rr_compound_graph_interface_at(graph,i,&v) ||
         v.signal_type!=3 || (v.rate_hz && rate && rate!=v.rate_hz))
         return NULL;
      if(v.rate_hz)rate=v.rate_hz;
      if(v.output)outputs++;else inputs++;
   }
   if(inputs!=1 || outputs!=1 ||
      (rate!=16000 && rate!=44100 && rate!=48000)) {
      if(reason && capacity)
         g_strlcpy(reason,"LV2: unresolved/unsupported public PCM clock",capacity);
      return NULL;
   }
   unsigned bound_in=0,bound_out=0;
   for(size_t i=0;i<rr_compound_graph_binding_count(graph);i++) {
      rr_compound_binding_view_t b={0};
      if(!rr_compound_graph_binding_at(graph,i,&b) ||
         strcmp(b.node_id,node.instance_id) || b.signal_type!=3 ||
         (b.rate_hz && b.rate_hz!=rate)) return NULL;
      if(b.output)bound_out++;else bound_in++;
   }
   if(bound_in!=1 || bound_out!=1) return NULL;
   /* Native LV2 identity is its canonical URI, never the Gst wrapper
    * factory name. Percent encoding makes the delimiter unambiguous. */
   const char *uri=node.plugin_id+4;
   if(!strstr(uri,"://") && !g_str_has_prefix(uri,"urn:")) {
      if(reason && capacity)
         g_strlcpy(reason,"LV2: expected canonical plugin URI, not a Gst factory",capacity);
      return NULL;
   }
   char *escaped=g_uri_escape_string(uri,NULL,FALSE);
   if(!escaped)return NULL;
   char *recipe=g_strdup_printf("lv2v1|%u|%s|%s",rate,
                                 node.instance_id,escaped);
   g_free(escaped);
   if(recipe && rate_out)*rate_out=rate;
   return recipe;
}
#endif
