// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_LV2_RECIPE_H
#define RR_LV2_RECIPE_H
/* One isolated native LV2 subprocess per IC page placement.
 * Explicit mono PCM DAG (fanout and opt-in mixing), no implicit conversion.
 * lv2v3|rate|nodes|edges|input-index|output-index|
 *   id|escaped-uri ... |from-index|to-index ...
 * Nodes are in deterministic topological order; edges index that order.
 */
#include <librustyrig/compound.graph.h>
#include <rustyscript/signal.gate.h>
#include <glib.h>
#include <string.h>
#define RR_LV2_CHAIN_MAX 16u
#define RR_LV2_EDGE_MAX 64u
#define RR_LV2_RECIPE_MAX 1023u

static inline char *rr_pipeline_compound_lv2_compile(
    const rr_compound_catalog_t *catalog,const char *definition,
    unsigned *rate_out,char *reason,size_t capacity) {
   if(reason && capacity)*reason=0;
   const rr_compound_graph_t *g=rr_compound_catalog_graph(catalog,definition);
   size_t n=g?rr_compound_graph_node_count(g):0;
   size_t edge_count=g?rr_compound_graph_wire_count(g):0;
   if(!g || rr_compound_graph_page_type(g)!=RR_COMPOUND_PAGE_LV2 ||
      !n || n>RR_LV2_CHAIN_MAX || edge_count>RR_LV2_EDGE_MAX ||
      rr_compound_graph_binding_count(g)<2)goto invalid;
   rr_compound_node_view_t nodes[RR_LV2_CHAIN_MAX]={0};
   int edges_from[RR_LV2_EDGE_MAX]={0},edges_to[RR_LV2_EDGE_MAX]={0};
   int degree[RR_LV2_CHAIN_MAX]={0},order[RR_LV2_CHAIN_MAX]={0};
   unsigned rate=0,inputs=0,outputs=0;
   for(size_t i=0;i<n;i++) {
      if(!rr_compound_graph_node_at(g,i,&nodes[i]) ||
         nodes[i].compound || !nodes[i].instance_id ||
         !*nodes[i].instance_id || strlen(nodes[i].instance_id)>=64 ||
         !nodes[i].provider || strcmp(nodes[i].provider,"lv2") ||
         !nodes[i].plugin_id ||
         !g_str_has_prefix(nodes[i].plugin_id,"lv2:"))goto invalid;
      const char *uri=nodes[i].plugin_id+4;
      if(!strstr(uri,"://") && !g_str_has_prefix(uri,"urn:"))goto invalid;
      for(const unsigned char *p=(const unsigned char *)nodes[i].instance_id;*p;p++)
         if(!g_ascii_isalnum(*p) && *p!='_' && *p!='-')goto invalid;
      for(size_t j=0;j<i;j++)
         if(!strcmp(nodes[i].instance_id,nodes[j].instance_id))goto invalid;
   }
   for(size_t i=0;i<rr_compound_graph_interface_count(g);i++) {
      rr_compound_interface_view_t p={0};
      if(!rr_compound_graph_interface_at(g,i,&p))goto invalid;
      if(p.signal_type==RR_SIGNAL_NUMBER ||
         p.signal_type==RR_SIGNAL_MIDI) {
         if(p.output || p.rate_hz)goto invalid;
         continue;
      }
      if(p.signal_type!=RR_SIGNAL_PCM ||
         (rate && p.rate_hz && rate!=p.rate_hz))goto invalid;
      if(p.rate_hz)rate=p.rate_hz;
      if(p.output)outputs++;else inputs++;
   }
   if(inputs!=1 || outputs!=1 ||
      (rate!=16000 && rate!=44100 && rate!=48000)) {
      if(reason && capacity)g_strlcpy(reason,
         "LV2: unresolved or unsupported public PCM clock",capacity);
      return NULL;
   }
   bool can_mix[RR_LV2_CHAIN_MAX]={0};
   for(size_t i=0;i<n;i++) {
      unsigned src=0,sink=0;
      for(size_t j=0;j<rr_compound_graph_port_count(g);j++) {
         rr_compound_port_view_t p={0};
         if(!rr_compound_graph_port_at(g,j,&p))goto invalid;
         if(strcmp(p.node_id,nodes[i].instance_id))continue;
         if(p.signal_type==RR_SIGNAL_NUMBER ||
            p.signal_type==RR_SIGNAL_MIDI) {
            if(p.output || p.rate_hz ||
               (p.signal_type==RR_SIGNAL_NUMBER &&
                (!g_str_has_prefix(p.port_id,"cv:") || !p.port_id[3])) ||
               (p.signal_type==RR_SIGNAL_MIDI &&
                strcmp(p.port_id,"midi")))goto invalid;
            continue;
         }
         if(p.signal_type!=RR_SIGNAL_PCM ||
            (p.rate_hz && p.rate_hz!=rate))goto invalid;
         if(p.output && !strcmp(p.port_id,"src"))src++;
         else if(!p.output && !strcmp(p.port_id,"sink")){
            sink++;can_mix[i]=p.allow_mix;
         } else goto invalid;
      }
      if(src!=1 || sink!=1)goto invalid;
   }
   int first=-1,last=-1;
   for(size_t i=0;i<rr_compound_graph_binding_count(g);i++) {
      rr_compound_binding_view_t b={0};
      if(!rr_compound_graph_binding_at(g,i,&b))goto invalid;
      if(b.signal_type==RR_SIGNAL_NUMBER ||
         b.signal_type==RR_SIGNAL_MIDI) {
         if(b.output || b.rate_hz ||
            (b.signal_type==RR_SIGNAL_NUMBER &&
             (!g_str_has_prefix(b.port_id,"cv:") || !b.port_id[3])) ||
            (b.signal_type==RR_SIGNAL_MIDI &&
             strcmp(b.port_id,"midi")))goto invalid;
         continue;
      }
      if(b.signal_type!=RR_SIGNAL_PCM ||
         (b.rate_hz && b.rate_hz!=rate))goto invalid;
      int k=-1;
      for(size_t j=0;j<n;j++)if(!strcmp(b.node_id,nodes[j].instance_id))k=(int)j;
      if(k<0)goto invalid;
      if(b.output && !strcmp(b.port_id,"src")) {
         if(last>=0)goto invalid;
         last=k;
      } else if(!b.output && !strcmp(b.port_id,"sink")) {
         if(first>=0)goto invalid;
         first=k;
      } else goto invalid;
   }
   if(first<0 || last<0)goto invalid;
   for(size_t i=0;i<edge_count;i++) {
      rr_compound_wire_view_t w={0};
      if(!rr_compound_graph_wire_at(g,i,&w) ||
         strcmp(w.output,"src") || strcmp(w.input,"sink"))goto invalid;
      int a=-1,b=-1;
      for(size_t j=0;j<n;j++) {
         if(!strcmp(nodes[j].instance_id,w.source))a=(int)j;
         if(!strcmp(nodes[j].instance_id,w.target))b=(int)j;
      }
      if(a<0 || b<0 || a==b)goto invalid;
      edges_from[i]=a;edges_to[i]=b;
      degree[b]++;
      if(degree[b]>1 && !can_mix[b])goto invalid;
   }
   /* Public input must not also take a private producer. Every node must
    * descend from that input and lead eventually to public output. */
   if(degree[first] || first==last && n!=1)goto invalid;
   if(first==last && edge_count)goto invalid;
   gboolean scheduled[RR_LV2_CHAIN_MAX]={0};
   int remaining[RR_LV2_CHAIN_MAX];
   memcpy(remaining,degree,n*sizeof(int));
   for(size_t i=0;i<n;i++) {
      int candidate=-1;
      for(size_t j=0;j<n;j++)
         if(!scheduled[j] && remaining[j]==0) {
            if(candidate<0 || strcmp(nodes[j].instance_id,
                                     nodes[candidate].instance_id)<0)
               candidate=(int)j;
         }
      if(candidate<0)goto invalid; /* cycle */
      order[i]=candidate;scheduled[candidate]=TRUE;
      for(size_t e=0;e<edge_count;e++)
         if(edges_from[e]==candidate)remaining[edges_to[e]]--;
   }
   gboolean reach[RR_LV2_CHAIN_MAX]={0},to_last[RR_LV2_CHAIN_MAX]={0};
   reach[first]=TRUE;to_last[last]=TRUE;
   for(size_t i=0;i<n;i++)
      for(size_t e=0;e<edge_count;e++)
         if(edges_from[e]==order[i] && reach[edges_from[e]])
            reach[edges_to[e]]=TRUE;
   for(size_t i=n;i>0;i--)
      for(size_t e=0;e<edge_count;e++)
         if(edges_to[e]==order[i-1] && to_last[edges_to[e]])
            to_last[edges_from[e]]=TRUE;
   for(size_t i=0;i<n;i++)
      if(!reach[i] || !to_last[i])goto invalid;
   int serial[RR_LV2_CHAIN_MAX];
   for(size_t i=0;i<n;i++)serial[order[i]]=(int)i;
   GString *result=g_string_new(NULL);
   g_string_append_printf(result,"lv2v3|%u|%zu|%zu|%d|%d",
                          rate,n,edge_count,serial[first],serial[last]);
   for(size_t i=0;i<n;i++) {
      int k=order[i];
      char *uri=g_uri_escape_string(nodes[k].plugin_id+4,NULL,FALSE);
      if(!uri){g_string_free(result,TRUE);goto invalid;}
      g_string_append_printf(result,"|%s|%s",nodes[k].instance_id,uri);
      g_free(uri);
   }
   for(size_t e=0;e<edge_count;e++)
      g_string_append_printf(result,"|%d|%d",
          serial[edges_from[e]],serial[edges_to[e]]);
   if(result->len>RR_LV2_RECIPE_MAX){
      g_string_free(result,TRUE);
      if(reason && capacity)
         g_strlcpy(reason,"LV2: graph exceeds worker recipe length",capacity);
      return NULL;
   }
   if(rate_out)*rate_out=rate;
   return g_string_free(result,FALSE);
invalid:
   if(reason && capacity && !*reason)
      g_strlcpy(reason,"LV2: invalid graph, cycle, mix, port or boundary",capacity);
   return NULL;
}
#endif
