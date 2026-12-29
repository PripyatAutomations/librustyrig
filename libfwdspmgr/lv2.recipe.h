// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_LV2_RECIPE_H
#define RR_LV2_RECIPE_H
/* Compile a complete mono native LV2 IC chain. A page is ONE worker,
 * regardless of the number of serial effects. All edges and ports are
 * explicit. Parallel branches, cycles, mixed clocks and unbound pins fail
 * closed until native multi-tap scheduling is implemented.
 *
 * Wire format (v2 only; experimental v1 intentionally retired):
 * lv2v2|rate|count|id|escaped-canonical-URI|id|escaped-URI|...
 * Nodes are serialized in signal-flow order, not editor insertion order.
 */
#include <librustyrig/compound.graph.h>
#include <glib.h>
#include <string.h>

#define RR_LV2_CHAIN_MAX 16u
#define RR_LV2_RECIPE_MAX 1023u

static inline char *rr_pipeline_compound_lv2_compile(
    const rr_compound_catalog_t *catalog,const char *definition,
    unsigned *rate_out,char *reason,size_t capacity) {
   if(reason && capacity)*reason=0;
   const rr_compound_graph_t *g=rr_compound_catalog_graph(catalog,definition);
   const size_t n=g?rr_compound_graph_node_count(g):0;
   if(!g || rr_compound_graph_page_type(g)!=RR_COMPOUND_PAGE_LV2 ||
      !n || n>RR_LV2_CHAIN_MAX ||
      rr_compound_graph_binding_count(g)!=2 ||
      rr_compound_graph_wire_count(g)!=n-1) {
      if(reason && capacity)
         g_strlcpy(reason,"LV2: require one linear chain with two public PCM pins",capacity);
      return NULL;
   }
   rr_compound_node_view_t nodes[RR_LV2_CHAIN_MAX]={0};
   int next[RR_LV2_CHAIN_MAX], indegree[RR_LV2_CHAIN_MAX]={0};
   unsigned rate=0,inputs=0,outputs=0;
   for(size_t i=0;i<n;i++) {
      if(!rr_compound_graph_node_at(g,i,&nodes[i]) || nodes[i].compound ||
         !nodes[i].instance_id || !*nodes[i].instance_id ||
         strlen(nodes[i].instance_id)>=64 ||
         !nodes[i].provider || strcmp(nodes[i].provider,"lv2") ||
         !nodes[i].plugin_id ||
         !g_str_has_prefix(nodes[i].plugin_id,"lv2:")) goto invalid;
      const char *uri=nodes[i].plugin_id+4;
      if(!strstr(uri,"://") && !g_str_has_prefix(uri,"urn:")) {
         if(reason && capacity)
            g_strlcpy(reason,"LV2: require canonical plugin URIs, not Gst factories",capacity);
         return NULL;
      }
      for(const unsigned char *p=(const unsigned char *)nodes[i].instance_id;*p;p++)
         if(!g_ascii_isalnum(*p) && *p!='_' && *p!='-')goto invalid;
      next[i]=-1;
   }
   for(size_t i=0;i<rr_compound_graph_interface_count(g);i++) {
      rr_compound_interface_view_t p={0};
      if(!rr_compound_graph_interface_at(g,i,&p) || p.signal_type!=3 ||
         (rate && p.rate_hz && p.rate_hz!=rate))goto invalid;
      if(p.rate_hz)rate=p.rate_hz;
      if(p.output)outputs++;else inputs++;
   }
   if(inputs!=1 || outputs!=1 ||
      (rate!=16000 && rate!=44100 && rate!=48000)) {
      if(reason && capacity)
         g_strlcpy(reason,"LV2: unresolved/unsupported public PCM clock",capacity);
      return NULL;
   }
   /* Each DSP node must declare exactly its mono sink and src. A control
    * property is not an audio pin; CV/Atom and stereo are not implicit. */
   for(size_t i=0;i<n;i++) {
      unsigned src=0,sink=0;
      for(size_t j=0;j<rr_compound_graph_port_count(g);j++) {
         rr_compound_port_view_t p={0};
         if(!rr_compound_graph_port_at(g,j,&p))goto invalid;
         if(strcmp(p.node_id,nodes[i].instance_id))continue;
         if(p.signal_type!=3 || (p.rate_hz && p.rate_hz!=rate))goto invalid;
         if(p.output && !strcmp(p.port_id,"src"))src++;
         else if(!p.output && !strcmp(p.port_id,"sink"))sink++;
         else goto invalid;
      }
      if(src!=1 || sink!=1)goto invalid;
   }
   int first=-1,last=-1;
   for(size_t i=0;i<2;i++) {
      rr_compound_binding_view_t b={0};
      if(!rr_compound_graph_binding_at(g,i,&b) || b.signal_type!=3 ||
         (b.rate_hz && b.rate_hz!=rate))goto invalid;
      int slot=-1;
      for(size_t j=0;j<n;j++)
         if(!strcmp(nodes[j].instance_id,b.node_id)){slot=(int)j;break;}
      if(slot<0)goto invalid;
      if(b.output && !strcmp(b.port_id,"src")) {
         if(last>=0)goto invalid;
         last=slot;
      } else if(!b.output && !strcmp(b.port_id,"sink")) {
         if(first>=0)goto invalid;
         first=slot;
      } else goto invalid;
   }
   if(first<0 || last<0)goto invalid;
   for(size_t i=0;i<n-1;i++) {
      rr_compound_wire_view_t w={0};
      if(!rr_compound_graph_wire_at(g,i,&w) ||
         strcmp(w.output,"src") || strcmp(w.input,"sink"))goto invalid;
      int from=-1,to=-1;
      for(size_t j=0;j<n;j++) {
         if(!strcmp(nodes[j].instance_id,w.source))from=(int)j;
         if(!strcmp(nodes[j].instance_id,w.target))to=(int)j;
      }
      if(from<0 || to<0 || from==to || next[from]>=0 ||
         ++indegree[to]!=1)goto invalid;
      next[from]=to;
   }
   if(indegree[first] || next[last]>=0)goto invalid;
   gboolean seen[RR_LV2_CHAIN_MAX]={0};
   GString *result=g_string_new(NULL);
   g_string_append_printf(result,"lv2v2|%u|%zu",rate,n);
   int at=first;
   for(size_t i=0;i<n;i++) {
      if(at<0 || seen[at]) {g_string_free(result,TRUE);goto invalid;}
      seen[at]=TRUE;
      char *escaped=g_uri_escape_string(nodes[at].plugin_id+4,NULL,FALSE);
      if(!escaped){g_string_free(result,TRUE);goto invalid;}
      g_string_append_printf(result,"|%s|%s",nodes[at].instance_id,escaped);
      g_free(escaped);
      at=next[at];
   }
   if(at>=0 || !seen[last] || result->len>RR_LV2_RECIPE_MAX) {
      g_string_free(result,TRUE);
      if(reason && capacity)
         g_strlcpy(reason,"LV2: chain disconnected or recipe exceeds worker limit",capacity);
      return NULL;
   }
   if(rate_out)*rate_out=rate;
   return g_string_free(result,FALSE);
invalid:
   if(reason && capacity && !*reason)
      g_strlcpy(reason,"LV2: incompatible chain, binding, port, or clock",capacity);
   return NULL;
}
#endif
