// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_LV2_RECIPE_H
#define RR_LV2_RECIPE_H
/* One isolated native LV2 subprocess per IC page placement.
 * Explicit mono PCM DAG (fanout and opt-in mixing), no implicit conversion.
 * lv2v4|rate|nodes|pcm-edges|input-index|output-index|aux-edges|
 *   id|escaped-uri ... |pcm-from|pcm-to ... |
 *   aux-from|aux-to|type|escaped-output-pin|escaped-input-pin ...
 * The INSIDE connector is the only public boundary; all other edges
 * remain entirely within this placed instance's subprocess.
 * Nodes are in deterministic topological order; edges index that order.
 */
#include <librustyrig/compound.graph.h>
#include <librustyscript/signal.gate.h>
#include <libfwdspmgr/lv2-worker-limits.h>
#include <glib.h>
#include <string.h>

static inline char *rr_pipeline_compound_lv2_compile(
    const rr_compound_catalog_t *catalog,const char *definition,
    unsigned *rate_out,char *reason,size_t capacity) {
   if(reason && capacity)*reason=0;
   const rr_compound_graph_t *g=rr_compound_catalog_graph(catalog,definition);
   size_t n=g?rr_compound_graph_node_count(g):0;
   size_t edge_count=0,aux_count=0;
   const size_t wire_count=g?rr_compound_graph_wire_count(g):0;
   if(!g || rr_compound_graph_page_type(g)!=RR_COMPOUND_PAGE_LV2 ||
      !n || n>RR_LV2_CHAIN_MAX || wire_count>RR_LV2_EDGE_MAX ||
      rr_compound_graph_binding_count(g)<2)goto invalid;
   rr_compound_node_view_t nodes[RR_LV2_CHAIN_MAX]={0};
   int edges_from[RR_LV2_EDGE_MAX]={0},edges_to[RR_LV2_EDGE_MAX]={0};
   int degree[RR_LV2_CHAIN_MAX]={0},order[RR_LV2_CHAIN_MAX]={0};
   int aux_from[RR_LV2_EDGE_MAX]={0},aux_to[RR_LV2_EDGE_MAX]={0};
   uint32_t aux_type[RR_LV2_EDGE_MAX]={0};
   const char *aux_out[RR_LV2_EDGE_MAX]={0},*aux_in[RR_LV2_EDGE_MAX]={0};
   unsigned rate=0,inputs=0,outputs=0;
   for(size_t i=0;i<n;i++) {
      if(!rr_compound_graph_node_at(g,i,&nodes[i]) ||
         nodes[i].compound || !nodes[i].instance_id ||
         !*nodes[i].instance_id || strlen(nodes[i].instance_id)>=64 ||
         !nodes[i].provider || strcmp(nodes[i].provider,"lv2") ||
         !nodes[i].plugin_id ||
         !g_str_has_prefix(nodes[i].plugin_id,"lv2:"))goto invalid;
      const char *uri=nodes[i].plugin_id+4;
      if(!strstr(uri,"://") && !g_str_has_prefix(uri,"urn:")) {
         if(reason && capacity)
            g_strlcpy(reason,"LV2: canonical plugin URI required",capacity);
         goto invalid;
      }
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
         if(p.rate_hz)goto invalid;
         continue;
      }
      if(p.signal_type!=RR_SIGNAL_PCM ||
         (rate && p.rate_hz && rate!=p.rate_hz))goto invalid;
      if(p.rate_hz)rate=p.rate_hz;
      if(p.output)outputs++;else inputs++;
   }
   /* Instrument pages may expose MIDI/CV in and PCM out, without an
    * invented PCM input or resampler. Every output still has a real clock. */
   if(inputs>1 || outputs!=1 ||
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
            if(p.rate_hz ||
               (p.signal_type==RR_SIGNAL_NUMBER &&
                (!g_str_has_prefix(p.port_id,"cv:") || !p.port_id[3])) ||
               (p.signal_type==RR_SIGNAL_MIDI &&
                (!g_str_has_prefix(p.port_id,"midi:") || !p.port_id[5])))goto invalid;
            continue;
         }
         if(p.signal_type!=RR_SIGNAL_PCM ||
            (p.rate_hz && p.rate_hz!=rate))goto invalid;
         if(p.output && !strcmp(p.port_id,"src"))src++;
         else if(!p.output && !strcmp(p.port_id,"sink")){
            sink++;can_mix[i]=p.allow_mix;
         } else goto invalid;
      }
      /* Native MIDI/CV helpers and instruments need not consume PCM.
       * Physical LV2 port availability is validated by the child. */
      if(src>1 || sink>1)goto invalid;
   }
   int first=-1,last=-1;
   for(size_t i=0;i<rr_compound_graph_binding_count(g);i++) {
      rr_compound_binding_view_t b={0};
      if(!rr_compound_graph_binding_at(g,i,&b))goto invalid;
      if(b.signal_type==RR_SIGNAL_NUMBER ||
         b.signal_type==RR_SIGNAL_MIDI) {
         if(b.rate_hz ||
            (b.signal_type==RR_SIGNAL_NUMBER &&
             (!g_str_has_prefix(b.port_id,"cv:") || !b.port_id[3])) ||
            (b.signal_type==RR_SIGNAL_MIDI &&
             (!g_str_has_prefix(b.port_id,"midi:") || !b.port_id[5])))goto invalid;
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
   if((inputs && first<0) || (!inputs && first>=0) || last<0)
      goto invalid;
   unsigned pcm_in[RR_LV2_CHAIN_MAX]={0};
   for(size_t i=0;i<wire_count;i++) {
      rr_compound_wire_view_t w={0};
      if(!rr_compound_graph_wire_at(g,i,&w))goto invalid;
      int a=-1,b=-1;
      for(size_t j=0;j<n;j++) {
         if(!strcmp(nodes[j].instance_id,w.source))a=(int)j;
         if(!strcmp(nodes[j].instance_id,w.target))b=(int)j;
      }
      if(a<0 || b<0 || a==b)goto invalid;
      rr_compound_port_view_t source={0},target={0};
      gboolean have_source=FALSE,have_target=FALSE;
      for(size_t j=0;j<rr_compound_graph_port_count(g);j++) {
         rr_compound_port_view_t p={0};
         if(!rr_compound_graph_port_at(g,j,&p))goto invalid;
         if(p.output && !strcmp(p.node_id,w.source) &&
            !strcmp(p.port_id,w.output)) {
            source=p;have_source=TRUE;
         }
         if(!p.output && !strcmp(p.node_id,w.target) &&
            !strcmp(p.port_id,w.input)) {
            target=p;have_target=TRUE;
         }
      }
      if(!have_source || !have_target ||
         source.signal_type!=target.signal_type ||
         (source.rate_hz && target.rate_hz &&
          source.rate_hz!=target.rate_hz))goto invalid;
      if(source.signal_type==RR_SIGNAL_PCM) {
         if(strcmp(w.output,"src") || strcmp(w.input,"sink") ||
            edge_count==RR_LV2_EDGE_MAX)goto invalid;
         edges_from[edge_count]=a;edges_to[edge_count++]=b;
         if(++pcm_in[b]>1 && !can_mix[b])goto invalid;
      } else if(source.signal_type==RR_SIGNAL_NUMBER ||
                source.signal_type==RR_SIGNAL_MIDI) {
         /* CV and MIDI are explicit, typed private ports. These are
          * scheduled in the same causal DAG as PCM, not used as audio. */
         if(source.rate_hz || target.rate_hz ||
            aux_count==RR_LV2_EDGE_MAX ||
            (source.signal_type==RR_SIGNAL_NUMBER &&
             (!g_str_has_prefix(w.output,"cv:") ||
              !g_str_has_prefix(w.input,"cv:"))) ||
            (source.signal_type==RR_SIGNAL_MIDI &&
             (!g_str_has_prefix(w.output,"midi:") ||
              !g_str_has_prefix(w.input,"midi:") ||
              !w.output[5] || !w.input[5])))
            goto invalid;
         for(size_t k=0;k<aux_count;k++)
            if(aux_to[k]==b && aux_type[k]==source.signal_type &&
               !strcmp(aux_in[k],w.input) && !target.allow_mix)
               goto invalid; /* no hidden CV sum or MIDI merge */
         aux_from[aux_count]=a;aux_to[aux_count]=b;
         aux_type[aux_count]=source.signal_type;
         aux_out[aux_count]=w.output;aux_in[aux_count]=w.input;
         aux_count++;
      } else {
         /* Other graph wire types remain legal on this page and may be
          * published via INSIDE. Their execution adapter is a separate
          * typed runtime contract; never coerce them into PCM. */
         goto invalid;
      }
      degree[b]++;
   }
   /* Public input must not also take a private producer. Every node must
    * descend from that input and lead eventually to public output. */
   if(first>=0 && pcm_in[first])goto invalid;
   if(first>=0 && first==last && edge_count)goto invalid;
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
      for(size_t e=0;e<aux_count;e++)
         if(aux_from[e]==candidate)remaining[aux_to[e]]--;
   }
   /* Every internal node must contribute causally to the published
    * PCM output, via PCM, CV or MIDI. This permits independent MIDI/CV
    * generators and synths, but rejects arbitrary disconnected effects. */
   gboolean to_last[RR_LV2_CHAIN_MAX]={0};
   to_last[last]=TRUE;
   for(size_t i=n;i>0;i--) {
      const int target=order[i-1];
      for(size_t e=0;e<edge_count;e++)
         if(edges_to[e]==target && to_last[target])
            to_last[edges_from[e]]=TRUE;
      for(size_t e=0;e<aux_count;e++)
         if(aux_to[e]==target && to_last[target])
            to_last[aux_from[e]]=TRUE;
   }
   for(size_t i=0;i<n;i++)if(!to_last[i])goto invalid;
   int serial[RR_LV2_CHAIN_MAX];
   for(size_t i=0;i<n;i++)serial[order[i]]=(int)i;
   GString *result=g_string_new(NULL);
   /* An input-index == node-count means a self-clocked instrument.
    * It must never receive a fabricated outer PCM cable. */
   g_string_append_printf(result,"lv2v4|%u|%zu|%zu|%zu|%d|%zu",
                          rate,n,edge_count,
                          first>=0?(size_t)serial[first]:n,
                          serial[last],aux_count);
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
   for(size_t e=0;e<aux_count;e++) {
      char *from=g_uri_escape_string(aux_out[e],NULL,FALSE);
      char *to=g_uri_escape_string(aux_in[e],NULL,FALSE);
      if(!from || !to) {
         g_free(from);g_free(to);g_string_free(result,TRUE);goto invalid;
      }
      g_string_append_printf(result,"|%d|%d|%u|%s|%s",
          serial[aux_from[e]],serial[aux_to[e]],aux_type[e],from,to);
      g_free(from);g_free(to);
   }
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
