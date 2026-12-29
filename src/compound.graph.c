// SPDX-License-Identifier: GPL-2.0-only
/* Provider-neutral hierarchical graph and execution-island planner. */
#include <librustyrig/compound.graph.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <math.h>
#include <glib.h>

enum { MAX_DEFS=64, MAX_NODES=128, MAX_PORTS=512, MAX_WIRES=512,
       MAX_BINDINGS=128, MAX_PROPERTIES=128, PLAN_NODES=2048,
       PLAN_WIRES=4096, PLAN_PORTS=8192, MAX_TARGETS=128 };
typedef struct {
   char id[RR_COMPOUND_NAME_MAX], plugin[160], provider[64], definition[RR_COMPOUND_NAME_MAX];
   bool compound;
   double x, y;
   char label[RR_COMPOUND_NAME_MAX];
} node_t;
typedef struct {
   char node[RR_COMPOUND_NAME_MAX], id[RR_COMPOUND_NAME_MAX];
   uint32_t type, rate;
   bool output, mix;
} port_t;
typedef struct {
   char src[RR_COMPOUND_NAME_MAX], out[RR_COMPOUND_NAME_MAX];
   char dst[RR_COMPOUND_NAME_MAX], in[RR_COMPOUND_NAME_MAX];
} wire_t;
typedef struct {
   char external[RR_COMPOUND_NAME_MAX], node[RR_COMPOUND_NAME_MAX], port[RR_COMPOUND_NAME_MAX];
   uint32_t type, rate;
   bool output, mix;
} binding_t;
typedef struct {
   char external[RR_COMPOUND_NAME_MAX], node[RR_COMPOUND_NAME_MAX], property[RR_COMPOUND_NAME_MAX];
} property_t;
struct rr_compound_graph {
   rr_compound_page_type_t page_type;
   size_t nodes, ports, wires, bindings, properties;
   node_t node[MAX_NODES];
   port_t port[MAX_PORTS];
   wire_t wire[MAX_WIRES];
   binding_t binding[MAX_BINDINGS];
   property_t property[MAX_PROPERTIES];
   /* Exact, inert configuration provenance (not the live worker recipe). */
   char import_source[8192];
};
typedef struct {
   char id[RR_COMPOUND_NAME_MAX];
   uint64_t revision;
   rr_compound_graph_t *graph;
} definition_t;
struct rr_compound_catalog {
   size_t count;
   definition_t defs[MAX_DEFS];
};
struct rr_compound_plan {
   size_t nodes, wires, islands, ports, port_capacity;
   rr_compound_plan_port_t *port; /* allocated only for declared pins */
   rr_compound_plan_node_t node[PLAN_NODES];
   rr_compound_plan_wire_t wire[PLAN_WIRES];
};
typedef struct {
   char path[RR_COMPOUND_PATH_MAX], port[RR_COMPOUND_NAME_MAX];
   uint32_t type, rate;
   bool mix;
} endpoint_t;
typedef struct {
   const rr_compound_catalog_t *catalog;
   rr_compound_plan_t *plan;
   const char *stack[RR_COMPOUND_MAX_DEPTH];
   size_t depth;
   char *error;
   size_t capacity;
} compile_t;

static bool name_ok(const char *s, size_t size) {
   if (!s || !*s || strlen(s)>=size) return false;
   for (const unsigned char *p=(const unsigned char *)s; *p; ++p)
      if (!isalnum(*p) && *p!='_' && *p!='-' && *p!='.' && *p!=':') return false;
   return true;
}
static bool text_ok(const char *s, size_t size) { return s && *s && strlen(s)<size; }
static void put(char *dst, const char *src) { strcpy(dst,src); } /* callers validate lengths */
static bool fail(compile_t *c, const char *fmt, ...) {
   if (c && c->error && c->capacity) {
      va_list ap; va_start(ap,fmt);
      vsnprintf(c->error,c->capacity,fmt,ap); va_end(ap);
   }
   return false;
}
static const node_t *node_find(const rr_compound_graph_t *g, const char *id) {
   if (!g || !id) return NULL;
   for (size_t i=0;i<g->nodes;i++) if (!strcmp(g->node[i].id,id)) return &g->node[i];
   return NULL;
}
static const definition_t *def_find(const rr_compound_catalog_t *c, const char *id) {
   if (!c || !id) return NULL;
   for (size_t i=0;i<c->count;i++) if (!strcmp(c->defs[i].id,id)) return &c->defs[i];
   return NULL;
}
static bool path_join(char *dst, size_t size, const char *prefix, const char *node) {
   int n=snprintf(dst,size,"%s%s%s",prefix,(prefix && *prefix)?"/":"",node);
   return n>0 && (size_t)n<size;
}
static bool port_meta(const rr_compound_catalog_t *catalog, const rr_compound_graph_t *graph,
   const char *node, const char *port, bool output, uint32_t *type, uint32_t *rate, bool *mix) {
   const node_t *n=node_find(graph,node);
   if (!n || !port) return false;
   if (n->compound) {
      const definition_t *d=def_find(catalog,n->definition);
      if (!d) return false;
      /* Shared public inputs can bind to multiple internal pins.
       * Resolve their effective contract, not the first binding's
       * potentially unconstrained rate or mix capability. */
      for (size_t i=0;i<rr_compound_graph_interface_count(d->graph);i++) {
         rr_compound_interface_view_t iface;
         if (rr_compound_graph_interface_at(d->graph,i,&iface) &&
             iface.output==output && !strcmp(iface.id,port)) {
            *type=iface.signal_type;
            *rate=iface.rate_hz;
            *mix=iface.allow_mix;
            return true;
         }
      }
   } else {
      for (size_t i=0;i<graph->ports;i++) {
         const port_t *p=&graph->port[i];
         if (!strcmp(p->node,node) && !strcmp(p->id,port) && p->output==output) {
            *type=p->type; *rate=p->rate; *mix=p->mix;
            return true;
         }
      }
   }
   return false;
}
static bool compatible(uint32_t a, uint32_t ar, uint32_t b, uint32_t br) {
   return a && a==b && (!ar || !br || ar==br);
}
static bool compound_provider_allowed(rr_compound_page_type_t type,
                                      const char *provider) {
   if (!provider) return false;
   if (type == RR_COMPOUND_PAGE_GRAPH)
      return strcmp(provider,"gst") && strcmp(provider,"gr") &&
             strcmp(provider,"lv2");
   /* The Gst LV2 wrapper is a GStreamer element: one pipeline may include
    * both ordinary Gst factories and resolved LV2 factories. */
   if (type == RR_COMPOUND_PAGE_GSTREAMER)
      return !strcmp(provider,"gst") || !strcmp(provider,"lv2");
   if (type == RR_COMPOUND_PAGE_GNURADIO) return !strcmp(provider,"gr");
   if (type == RR_COMPOUND_PAGE_LV2) return !strcmp(provider,"lv2");
   return false;
}
rr_compound_page_type_t rr_compound_graph_page_type(const rr_compound_graph_t *g) {
   return g ? g->page_type : RR_COMPOUND_PAGE_GRAPH;
}
bool rr_compound_graph_set_page_type(rr_compound_graph_t *g,
                                     rr_compound_page_type_t type) {
   if (!g || (int)type < RR_COMPOUND_PAGE_GRAPH ||
       type > RR_COMPOUND_PAGE_LV2) return false;
   /* Never turn a graph into a mismatched DSP subprocess by relabeling it.
    * Gst pages admit Gst elements and LV2 elements wrapped by Gst only. */
   if (type != RR_COMPOUND_PAGE_GRAPH)
      for (size_t i=0;i<g->nodes;i++)
         if (g->node[i].compound ||
             !compound_provider_allowed(type,g->node[i].provider)) return false;
   if (type == RR_COMPOUND_PAGE_GRAPH)
      for (size_t i=0;i<g->nodes;i++)
         if (!g->node[i].compound &&
             !compound_provider_allowed(type,g->node[i].provider)) return false;
   g->page_type=type;
   return true;
}
bool rr_compound_graph_import_source_set(rr_compound_graph_t *graph,
   const char *launch) {
   if (!graph || graph->page_type != RR_COMPOUND_PAGE_GSTREAMER ||
       !launch || !*launch || strlen(launch)>=sizeof(graph->import_source) ||
       !g_utf8_validate(launch,-1,NULL)) return false;
   for(const unsigned char *p=(const unsigned char *)launch;*p;p++)
      if(*p<32 || *p==127) return false;
   strcpy(graph->import_source,launch);
   return true;
}
const char *rr_compound_graph_import_source(const rr_compound_graph_t *graph) {
   return graph && graph->import_source[0] ? graph->import_source : NULL;
}
rr_compound_graph_t *rr_compound_graph_new(void) { return calloc(1,sizeof(rr_compound_graph_t)); }
void rr_compound_graph_free(rr_compound_graph_t *graph) { free(graph); }
rr_compound_graph_t *rr_compound_graph_clone(const rr_compound_graph_t *graph) {
   if (!graph) return NULL;
   rr_compound_graph_t *copy=malloc(sizeof(*copy));
   if (copy) memcpy(copy,graph,sizeof(*copy));
   return copy;
}
size_t rr_compound_graph_node_count(const rr_compound_graph_t *g) { return g?g->nodes:0; }
bool rr_compound_graph_node_at(const rr_compound_graph_t *g, size_t i, rr_compound_node_view_t *v) {
   if (!g || i>=g->nodes || !v) return false;
   const node_t *n=&g->node[i];
   *v=(rr_compound_node_view_t){.instance_id=n->id,.plugin_id=n->compound?NULL:n->plugin,
      .provider=n->compound?NULL:n->provider,.definition_id=n->compound?n->definition:NULL,
      .compound=n->compound,.x=n->x,.y=n->y,.label=n->label};
   return true;
}
bool rr_compound_graph_set_position(rr_compound_graph_t *g, const char *id, double x, double y) {
   if (!g || !id || !isfinite(x) || !isfinite(y)) return false;
   for (size_t i=0;i<g->nodes;i++) if (!strcmp(g->node[i].id,id)) {
      g->node[i].x=x; g->node[i].y=y; return true;
   }
   return false;
}
size_t rr_compound_graph_interface_count(const rr_compound_graph_t *g) {
   if (!g) return 0;
   size_t unique=0;
   for (size_t i=0;i<g->bindings;i++) {
      size_t j=0;
      for (;j<i;j++) if (!strcmp(g->binding[i].external,g->binding[j].external)) break;
      if (j==i) unique++;
   }
   return unique;
}
bool rr_compound_graph_interface_at(const rr_compound_graph_t *g, size_t index,
   rr_compound_interface_view_t *v) {
   if (!g || !v) return false;
   for (size_t i=0;i<g->bindings;i++) {
      size_t j=0;
      for (;j<i;j++) if (!strcmp(g->binding[i].external,g->binding[j].external)) break;
      if (j!=i) continue;
      if (index--) continue;
      const binding_t *b=&g->binding[i];
      bool mix=b->mix;
      uint32_t rate=b->rate;
      for (size_t k=i+1;k<g->bindings;k++) {
         const binding_t *other=&g->binding[k];
         if (strcmp(b->external,other->external)) continue;
         if (!other->mix) mix=false;
         /* Zero means unconstrained; a concrete internal rate must
          * still be visible regardless of insertion order. */
         if (!rate) rate=other->rate;
      }
      *v=(rr_compound_interface_view_t){.id=b->external,.signal_type=b->type,
         .rate_hz=rate,.output=b->output,.allow_mix=mix};
      return true;
   }
   return false;
}
size_t rr_compound_graph_port_count(const rr_compound_graph_t *g) {return g?g->ports:0;}
bool rr_compound_graph_port_at(const rr_compound_graph_t *g,size_t i,rr_compound_port_view_t *v) {
   if (!g || !v || i>=g->ports) return false;
   const port_t *p=&g->port[i];
   *v=(rr_compound_port_view_t){.node_id=p->node,.port_id=p->id,
      .signal_type=p->type,.rate_hz=p->rate,.output=p->output,.allow_mix=p->mix};
   return true;
}
size_t rr_compound_graph_binding_count(const rr_compound_graph_t *g) {return g?g->bindings:0;}
bool rr_compound_graph_binding_at(const rr_compound_graph_t *g,size_t i,rr_compound_binding_view_t *v) {
   if (!g || !v || i>=g->bindings) return false;
   const binding_t *b=&g->binding[i];
   *v=(rr_compound_binding_view_t){.external_id=b->external,.node_id=b->node,
      .port_id=b->port,.signal_type=b->type,.rate_hz=b->rate,
      .output=b->output,.allow_mix=b->mix};
   return true;
}
size_t rr_compound_graph_wire_count(const rr_compound_graph_t *g) { return g?g->wires:0; }
bool rr_compound_graph_wire_at(const rr_compound_graph_t *g, size_t i,
   rr_compound_wire_view_t *v) {
   if (!g || !v || i>=g->wires) return false;
   const wire_t *w=&g->wire[i];
   *v=(rr_compound_wire_view_t){.source=w->src,.output=w->out,.target=w->dst,.input=w->in};
   return true;
}
bool rr_compound_graph_add_native(rr_compound_graph_t *g,
   const char *id, const char *plugin, const char *provider) {
   if (!g || g->nodes==MAX_NODES || !name_ok(id,RR_COMPOUND_NAME_MAX) ||
       !text_ok(plugin,sizeof(g->node[0].plugin)) ||
       !name_ok(provider,sizeof(g->node[0].provider)) ||
       !compound_provider_allowed(g->page_type,provider) ||
       node_find(g,id)) return false;
   node_t *n=&g->node[g->nodes++];
   put(n->id,id); put(n->plugin,plugin); put(n->provider,provider);
   return true;
}
bool rr_compound_graph_add_instance(rr_compound_graph_t *g,
   const char *id, const char *definition_id) {
   if (!g || g->nodes==MAX_NODES || !name_ok(id,RR_COMPOUND_NAME_MAX) ||
       !name_ok(definition_id,RR_COMPOUND_NAME_MAX) || node_find(g,id) ||
       g->page_type != RR_COMPOUND_PAGE_GRAPH) return false;
   node_t *n=&g->node[g->nodes++];
   put(n->id,id); put(n->definition,definition_id); n->compound=true;
   return true;
}
bool rr_compound_graph_retarget_instance(rr_compound_graph_t *g,
   const char *instance,const char *definition) {
   if (!g || !instance || !name_ok(definition,RR_COMPOUND_NAME_MAX)) return false;
   for (size_t i=0;i<g->nodes;i++)
      if (g->node[i].compound && !strcmp(g->node[i].id,instance)) {
         put(g->node[i].definition,definition);
         return true;
      }
   return false;
}
bool rr_compound_graph_set_instance_label(rr_compound_graph_t *g,
   const char *instance, const char *label) {
   if (!g || !instance || !label || strlen(label)>=RR_COMPOUND_NAME_MAX ||
       !g_utf8_validate(label,-1,NULL)) return false;
   for (const unsigned char *p=(const unsigned char *)label;*p;p++)
      if (*p<32 || *p==127) return false;
   for (size_t i=0;i<g->nodes;i++)
      if (g->node[i].compound && !strcmp(g->node[i].id,instance)) {
         strcpy(g->node[i].label,label);
         return true;
      }
   return false;
}
bool rr_compound_graph_remove_instance(rr_compound_graph_t *g,const char *id) {
   if(!g || !id) return false;
   size_t at=0;
   while(at<g->nodes && strcmp(g->node[at].id,id)) at++;
   if(at==g->nodes) return false;
   for(size_t i=0;i<g->bindings;i++)
      if(!strcmp(g->binding[i].node,id)) return false;
   for(size_t i=0;i<g->properties;i++)
      if(!strcmp(g->property[i].node,id)) return false;
   for(size_t i=0;i<g->wires;)
      if(!strcmp(g->wire[i].src,id) || !strcmp(g->wire[i].dst,id)) {
         memmove(&g->wire[i],&g->wire[i+1],
            (g->wires-i-1)*sizeof(g->wire[0]));
         memset(&g->wire[--g->wires],0,sizeof(g->wire[0]));
      } else i++;
   for(size_t i=0;i<g->ports;)
      if(!strcmp(g->port[i].node,id)) {
         memmove(&g->port[i],&g->port[i+1],
            (g->ports-i-1)*sizeof(g->port[0]));
         memset(&g->port[--g->ports],0,sizeof(g->port[0]));
      } else i++;
   memmove(&g->node[at],&g->node[at+1],
      (g->nodes-at-1)*sizeof(g->node[0]));
   memset(&g->node[--g->nodes],0,sizeof(g->node[0]));
   return true;
}
bool rr_compound_graph_add_port(rr_compound_graph_t *g, const char *id,
   const char *port, uint32_t type, uint32_t rate, bool output, bool mix) {
   const node_t *n=node_find(g,id);
   if (!g || !n || n->compound || g->ports==MAX_PORTS ||
       !name_ok(port,RR_COMPOUND_NAME_MAX) || !type )
      return false;
   for (size_t i=0;i<g->ports;i++)
      if (!strcmp(g->port[i].node,id) && !strcmp(g->port[i].id,port)) return false;
   port_t *p=&g->port[g->ports++];
   put(p->node,id); put(p->id,port);
   p->type=type; p->rate=rate; p->output=output; p->mix=mix && !output;
   return true;
}
bool rr_compound_graph_set_input_mix(rr_compound_graph_t *g,
   const char *instance,const char *port,bool allow_mix) {
   if(!g || !instance || !port)return false;
   for(size_t i=0;i<g->ports;i++) {
      port_t *p=&g->port[i];
      if(strcmp(p->node,instance) || strcmp(p->id,port))continue;
      /* Mixing policy is independent of signal type. The concrete
       * executor must define how same-type producers combine; this
       * metadata never authorizes coercing a signal into PCM. */
      if(p->output)return false;
      if(!allow_mix) {
         unsigned producers=0;
         for(size_t j=0;j<g->wires;j++)
            if(!strcmp(g->wire[j].dst,instance) &&
               !strcmp(g->wire[j].in,port))producers++;
         if(producers>1)return false;
      }
      p->mix=allow_mix;
      return true;
   }
   return false;
}
bool rr_compound_graph_connect(rr_compound_graph_t *g, const rr_compound_catalog_t *cat,
   const char *src, const char *out, const char *dst, const char *in) {
   uint32_t a,ar,b,br; bool am,bm;
   if (!g || g->wires==MAX_WIRES || !name_ok(src,RR_COMPOUND_NAME_MAX) ||
       !name_ok(out,RR_COMPOUND_NAME_MAX) || !name_ok(dst,RR_COMPOUND_NAME_MAX) ||
       !name_ok(in,RR_COMPOUND_NAME_MAX) ||
       !port_meta(cat,g,src,out,true,&a,&ar,&am) ||
       !port_meta(cat,g,dst,in,false,&b,&br,&bm) || !compatible(a,ar,b,br)) return false;
   for (size_t i=0;i<g->wires;i++) {
      const wire_t *w=&g->wire[i];
      if (!strcmp(w->src,src) && !strcmp(w->out,out) &&
          !strcmp(w->dst,dst) && !strcmp(w->in,in)) return false;
      if (!bm && !strcmp(w->dst,dst) && !strcmp(w->in,in)) return false;
   }
   wire_t *w=&g->wire[g->wires++];
   put(w->src,src); put(w->out,out); put(w->dst,dst); put(w->in,in);
   return true;
}
bool rr_compound_graph_disconnect(rr_compound_graph_t *g,
   const char *src,const char *out,const char *dst,const char *in) {
   if(!g || !src || !out || !dst || !in) return false;
   for(size_t i=0;i<g->wires;i++) {
      const wire_t *w=&g->wire[i];
      if(strcmp(w->src,src) || strcmp(w->out,out) ||
         strcmp(w->dst,dst) || strcmp(w->in,in)) continue;
      memmove(&g->wire[i],&g->wire[i+1],
              (g->wires-i-1)*sizeof(g->wire[0]));
      memset(&g->wire[--g->wires],0,sizeof(g->wire[0]));
      return true;
   }
   return false;
}
bool rr_compound_graph_expose(rr_compound_graph_t *g, const rr_compound_catalog_t *cat,
   const char *external, bool output, const char *node, const char *port) {
   uint32_t type,rate; bool mix;
   if (!g || g->bindings==MAX_BINDINGS || !name_ok(external,RR_COMPOUND_NAME_MAX) ||
       !name_ok(node,RR_COMPOUND_NAME_MAX) || !name_ok(port,RR_COMPOUND_NAME_MAX) ||
       !port_meta(cat,g,node,port,output,&type,&rate,&mix)) return false;
   /* On a child page, exposed input drives a child's input, while exposed
    * output takes samples from a child's output. No synthetic wire is run. */
   for (size_t i=0;i<g->bindings;i++) {
      const binding_t *b=&g->binding[i];
      if (strcmp(b->external,external)) continue;
      if (b->output!=output || b->type!=type ||
          (b->rate && rate && b->rate!=rate) || output ||
          (!strcmp(b->node,node) && !strcmp(b->port,port))) return false;
   }
   binding_t *b=&g->binding[g->bindings++];
   put(b->external,external); put(b->node,node); put(b->port,port);
   b->type=type; b->rate=rate; b->output=output; b->mix=mix;
   return true;
}
bool rr_compound_graph_unexpose(rr_compound_graph_t *g,
   const char *external,bool output,const char *node,const char *port) {
   if(!g || !external || !node || !port) return false;
   for(size_t i=0;i<g->bindings;i++) {
      const binding_t *b=&g->binding[i];
      if(strcmp(b->external,external) || b->output!=output ||
         strcmp(b->node,node) || strcmp(b->port,port)) continue;
      memmove(&g->binding[i],&g->binding[i+1],
         (g->bindings-i-1)*sizeof(g->binding[0]));
      memset(&g->binding[--g->bindings],0,sizeof(g->binding[0]));
      return true;
   }
   return false;
}
size_t rr_compound_graph_property_count(const rr_compound_graph_t *g) {
   return g ? g->properties : 0;
}
bool rr_compound_graph_property_at(const rr_compound_graph_t *g,
   size_t index, rr_compound_property_view_t *view) {
   if (!g || !view || index >= g->properties) return false;
   const property_t *p=&g->property[index];
   *view=(rr_compound_property_view_t){
      .external_id=p->external,.node_id=p->node,.property_id=p->property
   };
   return true;
}
bool rr_compound_graph_expose_property(rr_compound_graph_t *g,
   const char *external, const char *node, const char *property) {
   if (!g || g->properties==MAX_PROPERTIES ||
       !name_ok(external,RR_COMPOUND_NAME_MAX) ||
       !name_ok(node,RR_COMPOUND_NAME_MAX) ||
       !name_ok(property,RR_COMPOUND_NAME_MAX)) return false;
   const node_t *owner=node_find(g,node);
   if (!owner || (g->page_type != RR_COMPOUND_PAGE_GRAPH &&
       (owner->compound ||
        !compound_provider_allowed(g->page_type,owner->provider))))
      return false;
   for (size_t i=0;i<g->properties;i++)
      if (!strcmp(g->property[i].external,external)) return false;
   property_t *p=&g->property[g->properties++];
   put(p->external,external); put(p->node,node); put(p->property,property);
   return true;
}
rr_compound_catalog_t *rr_compound_catalog_new(void) { return calloc(1,sizeof(rr_compound_catalog_t)); }
void rr_compound_catalog_free(rr_compound_catalog_t *catalog) {
   if (!catalog) return;
   for (size_t i=0;i<catalog->count;i++) rr_compound_graph_free(catalog->defs[i].graph);
   free(catalog);
}
const rr_compound_graph_t *rr_compound_catalog_graph(const rr_compound_catalog_t *cat,
   const char *id) {
   const definition_t *d=def_find(cat,id);
   return d?d->graph:NULL;
}
uint64_t rr_compound_catalog_revision(const rr_compound_catalog_t *cat, const char *id) {
   const definition_t *d=def_find(cat,id);
   return d?d->revision:0;
}
static bool resolve(const rr_compound_catalog_t *cat, const rr_compound_graph_t *g,
   const char *prefix, const char *node, const char *port, bool output,
   endpoint_t *targets, size_t *count, unsigned depth) {
   if (depth>RR_COMPOUND_MAX_DEPTH) return false;
   const node_t *n=node_find(g,node);
   if (!n) return false;
   char path[RR_COMPOUND_PATH_MAX];
   if (!path_join(path,sizeof(path),prefix,node)) return false;
   if (!n->compound) {
      uint32_t t,r; bool m;
      if (*count==MAX_TARGETS || !port_meta(cat,g,node,port,output,&t,&r,&m)) return false;
      endpoint_t *e=&targets[(*count)++];
      put(e->path,path); put(e->port,port);
      e->type=t; e->rate=r; e->mix=m;
      return true;
   }
   const definition_t *d=def_find(cat,n->definition);
   if (!d) return false;
   if (d->graph->page_type != RR_COMPOUND_PAGE_GRAPH) {
      /* A worker boundary is opaque. External routes land on the host
       * instance's declared pins; they never address internal factories. */
      uint32_t t,r; bool m;
      if (*count==MAX_TARGETS || !port_meta(cat,g,node,port,output,&t,&r,&m))
         return false;
      endpoint_t *e=&targets[(*count)++];
      put(e->path,path); put(e->port,port);
      e->type=t; e->rate=r; e->mix=m;
      return true;
   }
   size_t before=*count;
   for (size_t i=0;i<d->graph->bindings;i++) {
      const binding_t *b=&d->graph->binding[i];
      if (strcmp(b->external,port) || b->output!=output) continue;
      /* Interface input fans out; interface output is single-producer. */
      if (!resolve(cat,d->graph,path,b->node,b->port,output,targets,count,depth+1)) return false;
   }
   return *count>before;
}
static bool append_wire(compile_t *c, const endpoint_t *src, const endpoint_t *dst) {
   if (!compatible(src->type,src->rate,dst->type,dst->rate))
      return fail(c,"compound: incompatible flattened wire");
   if (c->plan->wires==PLAN_WIRES) return fail(c,"compound: wire limit exceeded");
   for (size_t i=0;i<c->plan->wires;i++) {
      const rr_compound_plan_wire_t *w=&c->plan->wire[i];
      if (strcmp(w->target,dst->path) || strcmp(w->input,dst->port)) continue;
      if (!strcmp(w->source,src->path) && !strcmp(w->output,src->port)) return true;
      if (!dst->mix) return fail(c,"compound: multiple producers for %s:%s",dst->path,dst->port);
      /* An AUTO-rate mixer input still has a single effective clock.
       * Do not silently combine two fixed, incompatible PCM clocks. */
      const uint32_t incoming_rate=src->rate?src->rate:dst->rate;
      if (w->rate_hz && incoming_rate && w->rate_hz!=incoming_rate)
         return fail(c,"compound: incompatible producer clocks for %s:%s",
                     dst->path,dst->port);
   }
   rr_compound_plan_wire_t *w=&c->plan->wire[c->plan->wires++];
   put(w->source,src->path); put(w->output,src->port);
   put(w->target,dst->path); put(w->input,dst->port);
   w->signal_type=src->type; w->rate_hz=src->rate?src->rate:dst->rate;
   return true;
}
static bool append_plan_port(compile_t *c,const char *path,
   const char *pin,uint32_t type,uint32_t rate,bool output,bool mix) {
   rr_compound_plan_t *plan=c->plan;
   if(plan->ports>=PLAN_PORTS)
      return fail(c,"compound: native port inventory limit exceeded");
   if(plan->ports==plan->port_capacity) {
      size_t next=plan->port_capacity?plan->port_capacity*2:32;
      if(next>PLAN_PORTS)next=PLAN_PORTS;
      rr_compound_plan_port_t *grown=realloc(
         plan->port,next*sizeof(*grown));
      if(!grown)return fail(c,"compound: out of memory for port inventory");
      plan->port=grown;
      plan->port_capacity=next;
   }
   rr_compound_plan_port_t *row=&plan->port[plan->ports++];
   *row=(rr_compound_plan_port_t){0};
   put(row->path,path);put(row->pin,pin);
   row->signal_type=type;row->rate_hz=rate;
   row->output=output;row->allow_mix=mix;
   return true;
}
static bool compile_graph(compile_t *c, const rr_compound_graph_t *g, const char *prefix) {
   if (!g) return fail(c,"compound: null graph");
   for (size_t i=0;i<g->bindings;i++) {
      const binding_t *b=&g->binding[i];
      uint32_t type,rate; bool mix;
      if (!port_meta(c->catalog,g,b->node,b->port,b->output,&type,&rate,&mix) ||
          b->type!=type || (b->rate && rate && b->rate!=rate))
         return fail(c,"compound: invalid interface %s",b->external);
   }
   for (size_t i=0;i<g->properties;i++) {
      const property_t *p=&g->property[i];
      char resolved_path[RR_COMPOUND_PATH_MAX], resolved_property[RR_COMPOUND_NAME_MAX];
      if (!rr_compound_resolve_property(c->catalog,g,p->node,p->property,
             resolved_path,sizeof(resolved_path),resolved_property,sizeof(resolved_property)))
         return fail(c,"compound: invalid promoted property %s",p->external);
   }
   for (size_t i=0;i<g->nodes;i++) {
      const node_t *n=&g->node[i];
      char path[RR_COMPOUND_PATH_MAX];
      if (!path_join(path,sizeof(path),prefix,n->id))
         return fail(c,"compound: instance path too long");
      if (!n->compound) {
         if (c->plan->nodes==PLAN_NODES) return fail(c,"compound: node limit exceeded");
         rr_compound_plan_node_t *out=&c->plan->node[c->plan->nodes++];
         put(out->path,path); put(out->plugin_id,n->plugin); put(out->provider,n->provider);
         out->page_type=g->page_type;
         /* No wire is required for an IC to expose a useful input or
          * output. Preserve every exact provider socket contract. */
         for(size_t p=0;p<g->ports;p++) {
            const port_t *port=&g->port[p];
            if(strcmp(port->node,n->id))continue;
            if(!append_plan_port(c,path,port->id,port->type,
                  port->rate,port->output,port->mix))return false;
         }
         continue;
      }
      const definition_t *d=def_find(c->catalog,n->definition);
      if (!d) return fail(c,"compound: missing definition %s",n->definition);
      if (c->depth==RR_COMPOUND_MAX_DEPTH)
         return fail(c,"compound: nesting depth exceeded");
      for (size_t j=0;j<c->depth;j++) if (!strcmp(c->stack[j],d->id))
         return fail(c,"compound: recursive definition %s",d->id);
      if (d->graph->page_type != RR_COMPOUND_PAGE_GRAPH) {
         /* Compile one subprocess host; its private children are compiled
          * only by the corresponding worker backend, not this parent. */
         if (c->plan->nodes==PLAN_NODES)
            return fail(c,"compound: host node limit exceeded");
         rr_compound_plan_node_t *host=&c->plan->node[c->plan->nodes++];
         put(host->path,path);
         put(host->plugin_id,d->id);
         put(host->provider,d->graph->page_type==RR_COMPOUND_PAGE_GSTREAMER ?
                            "gst-host" : d->graph->page_type==RR_COMPOUND_PAGE_GNURADIO ?
                            "gr-host" : "lv2-host");
         host->page_type=d->graph->page_type;
         host->definition_revision=d->revision;
         /* Opaque workers retain only their explicitly published public
          * pins; their internal elements remain private to that backend. */
         for(size_t p=0;p<rr_compound_graph_interface_count(d->graph);p++) {
            rr_compound_interface_view_t port={0};
            if(!rr_compound_graph_interface_at(d->graph,p,&port) ||
               !append_plan_port(c,path,port.id,port.signal_type,
                  port.rate_hz,port.output,port.allow_mix))
               return false;
         }
         continue;
      }
      c->stack[c->depth++]=d->id;
      bool ok=compile_graph(c,d->graph,path);
      c->depth--;
      if (!ok) return false;
   }
   /* Compile all wires AFTER descending into children; port references
    * resolve through the virtual interface glue to native endpoints. */
   for (size_t i=0;i<g->wires;i++) {
      const wire_t *w=&g->wire[i];
      uint32_t st,sr,dt,dr; bool sm,dm;
      if (!port_meta(c->catalog,g,w->src,w->out,true,&st,&sr,&sm) ||
          !port_meta(c->catalog,g,w->dst,w->in,false,&dt,&dr,&dm) ||
          !compatible(st,sr,dt,dr))
         return fail(c,"compound: invalid wire %s:%s -> %s:%s",
                     w->src,w->out,w->dst,w->in);
      endpoint_t sources[MAX_TARGETS],targets[MAX_TARGETS];
      size_t ns=0,nt=0;
      if (!resolve(c->catalog,g,prefix,w->src,w->out,true,sources,&ns,0) ||
          !resolve(c->catalog,g,prefix,w->dst,w->in,false,targets,&nt,0))
         return fail(c,"compound: unresolved wire endpoint");
      for (size_t a=0;a<ns;a++) for (size_t b=0;b<nt;b++)
         if (!append_wire(c,&sources[a],&targets[b])) return false;
   }
   return true;
}
static size_t plan_node_index(const rr_compound_plan_t *plan, const char *path) {
   for (size_t i=0;i<plan->nodes;i++) if (!strcmp(plan->node[i].path,path)) return i;
   return plan->nodes;
}
static size_t leader(size_t *parent, size_t i) {
   while (parent[i]!=i) { parent[i]=parent[parent[i]]; i=parent[i]; }
   return i;
}
static bool assign_islands(compile_t *c) {
   size_t *parent=malloc(c->plan->nodes*sizeof(size_t));
   if (!parent && c->plan->nodes) return fail(c,"compound: out of memory");
   for (size_t i=0;i<c->plan->nodes;i++) parent[i]=i;
   for (size_t i=0;i<c->plan->wires;i++) {
      const rr_compound_plan_wire_t *w=&c->plan->wire[i];
      size_t a=plan_node_index(c->plan,w->source),b=plan_node_index(c->plan,w->target);
      if (a==c->plan->nodes || b==c->plan->nodes) {
         free(parent); return fail(c,"compound: missing flattened node");
      }
      if (strcmp(c->plan->node[a].provider,c->plan->node[b].provider)) continue;
      a=leader(parent,a); b=leader(parent,b);
      if (a!=b) parent[b]=a;
   }
   size_t *island=calloc(c->plan->nodes,sizeof(size_t));
   if (!island && c->plan->nodes) {
      free(parent);
      return fail(c,"compound: out of memory");
   }
   for (size_t i=0;i<c->plan->nodes;i++) {
      size_t root=leader(parent,i);
      if (!island[root]) island[root]=++c->plan->islands;
      c->plan->node[i].island=(unsigned)island[root];
   }
   free(parent); free(island);
   return true;
}
rr_compound_plan_t *rr_compound_plan_build(const rr_compound_catalog_t *cat,
   const rr_compound_graph_t *root, char *error, size_t capacity) {
   if (error && capacity) *error=0;
   if (!cat || !root) {
      if (error && capacity) snprintf(error,capacity,"compound: missing catalog/root");
      return NULL;
   }
   rr_compound_plan_t *plan=calloc(1,sizeof(*plan));
   if (!plan) {
      if (error && capacity) snprintf(error,capacity,"compound: out of memory");
      return NULL;
   }
   compile_t c={.catalog=cat,.plan=plan,.error=error,.capacity=capacity};
   if (!compile_graph(&c,root,"") || !assign_islands(&c)) {
      rr_compound_plan_free(plan); return NULL;
   }
   return plan;
}
rr_compound_plan_t *rr_compound_subprocess_plan_build(
   const rr_compound_catalog_t *cat,const char *definition,
   char *error,size_t capacity) {
   if (error && capacity) *error=0;
   const definition_t *d=def_find(cat,definition);
   if (!d || d->graph->page_type==RR_COMPOUND_PAGE_GRAPH) {
      if (error && capacity)
         snprintf(error,capacity,"compound: not a specialized worker definition");
      return NULL;
   }
   rr_compound_plan_t *plan=rr_compound_plan_build(cat,d->graph,error,capacity);
   if (!plan) return NULL;
   /* Worker plans cannot contain nested compound hosts or primitives
    * outside their execution domain. LV2 nodes share the Gst execution
    * domain when their plugin IDs resolve to Gst LV2 element factories. */
   for (size_t i=0;i<plan->nodes;i++)
      if (plan->node[i].page_type!=d->graph->page_type) {
         if (error && capacity)
            snprintf(error,capacity,"compound: mixed worker execution domains");
         rr_compound_plan_free(plan);
         return NULL;
      }
   return plan;
}
rr_compound_plan_t *rr_compound_plan_clone(const rr_compound_plan_t *plan) {
   if(!plan)return NULL;
   rr_compound_plan_t *copy=malloc(sizeof(*copy));
   if(!copy)return NULL;
   memcpy(copy,plan,sizeof(*copy));
   copy->port=NULL;
   copy->port_capacity=0;
   if(plan->ports) {
      copy->port=malloc(plan->ports*sizeof(*copy->port));
      if(!copy->port) {free(copy);return NULL;}
      memcpy(copy->port,plan->port,plan->ports*sizeof(*copy->port));
      copy->port_capacity=plan->ports;
   }
   return copy;
}
void rr_compound_plan_free(rr_compound_plan_t *plan) {
   if(!plan)return;
   free(plan->port);
   free(plan);
}
size_t rr_compound_plan_node_count(const rr_compound_plan_t *plan) { return plan?plan->nodes:0; }
size_t rr_compound_plan_wire_count(const rr_compound_plan_t *plan) { return plan?plan->wires:0; }
size_t rr_compound_plan_port_count(const rr_compound_plan_t *plan) {
   return plan?plan->ports:0;
}
const rr_compound_plan_port_t *rr_compound_plan_port(
   const rr_compound_plan_t *plan,size_t index) {
   return plan && index<plan->ports?&plan->port[index]:NULL;
}
rr_compound_clock_status_t rr_compound_plan_pcm_clock(
   const rr_compound_plan_t *plan,const char *path,uint32_t *rate_hz) {
   if(rate_hz)*rate_hz=0;
   if(!plan || !path || !*path)return RR_COMPOUND_CLOCK_UNSUPPORTED;
   bool found=false;
   uint32_t fixed=0;
   for(size_t i=0;i<plan->ports;i++) {
      const rr_compound_plan_port_t *p=&plan->port[i];
      if(strcmp(p->path,path) || p->signal_type!=3u)continue;
      found=true;
      if(p->rate_hz && fixed && fixed!=p->rate_hz)
         return RR_COMPOUND_CLOCK_CONFLICT;
      if(p->rate_hz)fixed=p->rate_hz;
   }
   if(!found)return RR_COMPOUND_CLOCK_UNSUPPORTED;
   for(size_t i=0;i<plan->wires;i++) {
      const rr_compound_plan_wire_t *w=&plan->wire[i];
      if(w->signal_type!=3u || !w->rate_hz)continue;
      /* Only a wire actually connected to this declared PCM socket can
       * constrain its clock. The connection has already been validated
       * by the compound compiler; no unrelated nearby block is used. */
      bool endpoint=false;
      for(size_t j=0;j<plan->ports && !endpoint;j++) {
         const rr_compound_plan_port_t *p=&plan->port[j];
         if(strcmp(p->path,path) || p->signal_type!=3u)continue;
         endpoint=(!strcmp(w->source,path) && p->output &&
                   !strcmp(w->output,p->pin)) ||
                  (!strcmp(w->target,path) && !p->output &&
                   !strcmp(w->input,p->pin));
      }
      if(!endpoint)continue;
      if(fixed && fixed!=w->rate_hz)
         return RR_COMPOUND_CLOCK_CONFLICT;
      fixed=w->rate_hz;
   }
   if(!fixed)return RR_COMPOUND_CLOCK_UNKNOWN;
   if(rate_hz)*rate_hz=fixed;
   return RR_COMPOUND_CLOCK_RESOLVED;
}

size_t rr_compound_plan_island_count(const rr_compound_plan_t *plan) { return plan?plan->islands:0; }
const rr_compound_plan_node_t *rr_compound_plan_node(const rr_compound_plan_t *plan, size_t i) {
   return plan && i<plan->nodes?&plan->node[i]:NULL;
}
const rr_compound_plan_wire_t *rr_compound_plan_wire(const rr_compound_plan_t *plan, size_t i) {
   return plan && i<plan->wires?&plan->wire[i]:NULL;
}
bool rr_compound_catalog_publish(rr_compound_catalog_t *cat, const char *id,
   uint64_t revision, rr_compound_graph_t *g, char *error, size_t capacity) {
   if (error && capacity) *error=0;
   if (!cat || !g || !revision || !name_ok(id,RR_COMPOUND_NAME_MAX)) return false;
   size_t i=0;
   while (i<cat->count && strcmp(cat->defs[i].id,id)) i++;
   /* When full, a new ID has index MAX_DEFS: do not read defs[i]
    * until the capacity check has rejected that out-of-bounds slot. */
   if (i==MAX_DEFS || (i<cat->count && cat->defs[i].revision>=revision)) {
      if (error && capacity)
         snprintf(error,capacity,"compound: definition limit or stale revision");
      return false;
   }
   bool existing=i<cat->count;
   definition_t old={0};
   if (existing) old=cat->defs[i];
   if (!existing) {
      cat->count++;
      put(cat->defs[i].id,id);
   }
   cat->defs[i].graph=g; cat->defs[i].revision=revision;
   /* A published revision must keep the entire catalog compilable.
    * Check all existing dependents against the candidate definition before
    * releasing the previous version. Runtime roots still require a separate
    * authorized activation transaction. */
   bool ok=true;
   for (size_t k=0;k<cat->count && ok;k++) {
      rr_compound_graph_t *root=rr_compound_graph_new();
      ok=root && rr_compound_graph_add_instance(root,"validate",cat->defs[k].id);
      rr_compound_plan_t *plan=ok?rr_compound_plan_build(cat,root,error,capacity):NULL;
      ok=plan!=NULL;
      rr_compound_plan_free(plan); rr_compound_graph_free(root);
      /* Opaque host compilation must never make an invalid worker graph
       * appear publishable. Validate that definition's private graph in
       * its own domain, including its pins, property names and links. */
      if (ok && cat->defs[k].graph->page_type != RR_COMPOUND_PAGE_GRAPH) {
         plan=rr_compound_plan_build(cat,cat->defs[k].graph,error,capacity);
         ok=plan!=NULL;
         rr_compound_plan_free(plan);
      }
   }
   if (!ok) {
      if (existing) cat->defs[i]=old;
      else { memset(&cat->defs[i],0,sizeof(cat->defs[i])); cat->count--; }
      return false;
   }
   if (existing && old.graph!=g) rr_compound_graph_free(old.graph);
   return true;
}
char *rr_compound_catalog_set_placement_label(
   const char *serialized,const char *owner,const char *instance,
   const char *label,char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!serialized || !owner || !instance || !label) return NULL;
   rr_compound_catalog_t *catalog=rr_compound_catalog_parse(
      serialized,error,capacity);
   if(!catalog) return NULL;
   const rr_compound_graph_t *root=rr_compound_catalog_graph(catalog,owner);
   const node_t *target=node_find(root,instance);
   uint64_t revision=rr_compound_catalog_revision(catalog,owner);
   rr_compound_graph_t *draft=root && target && target->compound?
      rr_compound_graph_clone(root):NULL;
   bool ok=draft && revision && revision<UINT64_MAX &&
      rr_compound_graph_set_instance_label(draft,instance,label);
   if(ok) {
      ok=rr_compound_catalog_publish(catalog,owner,revision+1,
         draft,error,capacity);
      if(ok) draft=NULL;
   }
   char *result=ok?rr_compound_catalog_format(catalog):NULL;
   if(!result && error && capacity && !*error)
      snprintf(error,capacity,"Invalid IC label or placement");
   rr_compound_graph_free(draft);
   rr_compound_catalog_free(catalog);
   return result;
}
char *rr_compound_catalog_unexpose_binding(
   const char *serialized,const char *definition,
   const char *external,bool output,const char *node,const char *port,
   char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!serialized || !definition || !external || !node || !port)
      return NULL;
   rr_compound_catalog_t *catalog=rr_compound_catalog_parse(
      serialized,error,capacity);
   if(!catalog) return NULL;
   const rr_compound_graph_t *old=rr_compound_catalog_graph(catalog,definition);
   uint64_t revision=rr_compound_catalog_revision(catalog,definition);
   rr_compound_graph_t *edited=old?rr_compound_graph_clone(old):NULL;
   bool ok=edited && revision && revision<UINT64_MAX &&
      rr_compound_graph_unexpose(edited,external,output,node,port);
   if(ok) {
      ok=rr_compound_catalog_publish(catalog,definition,revision+1,
         edited,error,capacity);
      if(ok) edited=NULL;
   }
   char *result=ok?rr_compound_catalog_format(catalog):NULL;
   if(!result && error && capacity && !*error)
      snprintf(error,capacity,
         "Public IC binding is missing or still required by another instance");
   rr_compound_graph_free(edited);
   rr_compound_catalog_free(catalog);
   return result;
}
bool rr_compound_catalog_definition_has_contents(
   const rr_compound_catalog_t *cat,const char *id) {
   const rr_compound_graph_t *g=rr_compound_catalog_graph(cat,id);
   return g && (g->nodes || g->ports || g->wires ||
      g->bindings || g->properties || g->import_source[0]);
}
bool rr_compound_catalog_remove(rr_compound_catalog_t *cat,const char *id) {
   if(!cat || !id) return false;
   size_t index=0;
   while(index<cat->count && strcmp(cat->defs[index].id,id)) index++;
   if(index==cat->count) return false;
   for(size_t d=0;d<cat->count;d++) {
      if(d==index) continue;
      const rr_compound_graph_t *graph=cat->defs[d].graph;
      for(size_t n=0;graph && n<graph->nodes;n++)
         if(graph->node[n].compound &&
            !strcmp(graph->node[n].definition,id)) return false;
   }
   rr_compound_graph_free(cat->defs[index].graph);
   memmove(&cat->defs[index],&cat->defs[index+1],
      (cat->count-index-1)*sizeof(cat->defs[0]));
   memset(&cat->defs[--cat->count],0,sizeof(cat->defs[0]));
   return true;
}
char *rr_compound_catalog_unplace_and_remove(
   const rr_compound_catalog_t *source,const char *definition,
   size_t *instances_removed,size_t *wires_removed,
   char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(instances_removed) *instances_removed=0;
   if(wires_removed) *wires_removed=0;
   if(!source || !definition || !rr_compound_catalog_graph(source,definition))
      return NULL;
   /* A catalog definition may be the ONLY persisted copy of a typed or
    * Routing schematic. The legacy page registry cannot represent its
    * private nodes: unplace must never silently discard that content. */
   if(rr_compound_catalog_definition_has_contents(source,definition)) {
      if(error && capacity) snprintf(error,capacity,
         "IC %s contains a private schematic; migrate its nodes and "
         "interface before converting the page",definition);
      return NULL;
   }
   char *snapshot=rr_compound_catalog_format(source);
   rr_compound_catalog_t *draft=snapshot?
      rr_compound_catalog_parse(snapshot,error,capacity):NULL;
   rr_compound_catalog_text_free(snapshot);
   if(!draft) return NULL;
   size_t removed=0,wires=0;
   bool ok=true;
   /* Never edit the definition's own private graph: it will be retired,
    * and its original contents belong to the surviving normal page. */
   for(size_t d=0;d<draft->count && ok;d++) {
      definition_t *owner=&draft->defs[d];
      if(!strcmp(owner->id,definition)) continue;
      /* Work on an unpublished copy. A rejected revision may never
       * modify its currently catalog-owned definition in place. */
      rr_compound_graph_t *graph=rr_compound_graph_clone(owner->graph);
      if(!graph) { ok=false;break; }
      bool changed=false;
      for(size_t n=0;n<graph->nodes;) {
         node_t *node=&graph->node[n];
         if(!node->compound || strcmp(node->definition,definition)) {
            n++;continue;
         }
         char id[RR_COMPOUND_NAME_MAX];
         put(id,node->id);
         size_t before=graph->wires;
         if(!rr_compound_graph_remove_instance(graph,id)) {
            if(error && capacity) snprintf(error,capacity,
               "IC %s is exposed by %s; disconnect its public interface first",
               id,owner->id);
            ok=false;break;
         }
         wires+=before-graph->wires;
         removed++;
         changed=true;
      }
      if(changed && ok) {
         if(owner->revision==UINT64_MAX) {
            ok=false;
         } else {
            /* Publish owns graph on success; a failure leaves the original
             * catalog definition and its revision completely unchanged. */
            char id[RR_COMPOUND_NAME_MAX];
            put(id,owner->id);
            uint64_t revision=owner->revision+1;
            ok=rr_compound_catalog_publish(draft,id,revision,graph,error,capacity);
            if(ok) graph=NULL;
         }
      }
      rr_compound_graph_free(graph);
   }
   if(ok) ok=rr_compound_catalog_remove(draft,definition);
   char *result=ok?rr_compound_catalog_format(draft):NULL;
   if(result) {
      rr_compound_catalog_t *verified=rr_compound_catalog_parse(result,error,capacity);
      if(!verified) { rr_compound_catalog_text_free(result);result=NULL; }
      rr_compound_catalog_free(verified);
   }
   if(!result && error && capacity && !*error)
      snprintf(error,capacity,"IC dependent graph cannot be safely converted");
   if(result) {
      if(instances_removed) *instances_removed=removed;
      if(wires_removed) *wires_removed=wires;
   }
   rr_compound_catalog_free(draft);
   return result;
}
static bool property_resolve(const rr_compound_catalog_t *cat, const rr_compound_graph_t *g,
   const char *prefix, const char *instance, const char *prop,
   char *path, size_t path_len, char *property, size_t property_len, unsigned depth) {
   if (depth>RR_COMPOUND_MAX_DEPTH) return false;
   const node_t *n=node_find(g,instance);
   if (!n) return false;
   char next[RR_COMPOUND_PATH_MAX];
   if (!path_join(next,sizeof(next),prefix,instance)) return false;
   if (!n->compound) {
      if (strlen(next)>=path_len || strlen(prop)>=property_len) return false;
      put(path,next); put(property,prop); return true;
   }
   const definition_t *d=def_find(cat,n->definition);
   if (!d) return false;
   for (size_t i=0;i<d->graph->properties;i++) {
      const property_t *p=&d->graph->property[i];
      if (!strcmp(p->external,prop))
         return property_resolve(cat,d->graph,next,p->node,p->property,
                                 path,path_len,property,property_len,depth+1);
   }
   return false;
}
bool rr_compound_resolve_property(const rr_compound_catalog_t *cat,
   const rr_compound_graph_t *parent, const char *instance, const char *property,
   char *path, size_t path_len, char *native_property, size_t prop_len) {
   return cat && parent && name_ok(instance,RR_COMPOUND_NAME_MAX) &&
      name_ok(property,RR_COMPOUND_NAME_MAX) && path && path_len &&
      native_property && prop_len &&
      property_resolve(cat,parent,"",instance,property,path,path_len,native_property,prop_len,0);
}

/* Model-only collapse: selection becomes a child schematic, virtual interface
 * pins replace crossing connections, and the parent retains all external
 * instance identities. Nothing changes until both plans validate. */
bool rr_compound_graph_collapse_selection(rr_compound_catalog_t *cat,
   rr_compound_graph_t **graph, const char *const *ids, size_t count,
   const char *definition, const char *instance, uint64_t revision,
   char *error, size_t capacity) {
   if (error && capacity) *error=0;
   if (!cat || !graph || !*graph || !ids || !count || !revision ||
       !name_ok(definition,RR_COMPOUND_NAME_MAX) ||
       !name_ok(instance,RR_COMPOUND_NAME_MAX) ||
       def_find(cat,definition) || cat->count==MAX_DEFS ||
       node_find(*graph,instance)) return false;
   const rr_compound_graph_t *src=*graph;
   if (src->page_type != RR_COMPOUND_PAGE_GRAPH) return false;
   bool picked[MAX_NODES]={false};
   double x=0,y=0;
   for (size_t i=0;i<count;i++) {
      if (!name_ok(ids[i],RR_COMPOUND_NAME_MAX)) return false;
      size_t n=0;
      while (n<src->nodes && strcmp(src->node[n].id,ids[i])) n++;
      if (n==src->nodes || picked[n]) return false;
      picked[n]=true;
      x+=src->node[n].x; y+=src->node[n].y;
   }
   /* The interface of an existing compound-definition page must keep its
    * own published port/property IDs; don't silently move its glue targets. */
   for (size_t i=0;i<src->bindings;i++) {
      const char *node=src->binding[i].node;
      for (size_t j=0;j<src->nodes;j++) if (picked[j] && !strcmp(src->node[j].id,node))
         return false;
   }
   for (size_t i=0;i<src->properties;i++) {
      const char *node=src->property[i].node;
      for (size_t j=0;j<src->nodes;j++) if (picked[j] && !strcmp(src->node[j].id,node))
         return false;
   }
   rr_compound_graph_t *child=rr_compound_graph_new(), *parent=rr_compound_graph_new();
   if (!child || !parent) {
      rr_compound_graph_free(child);
      rr_compound_graph_free(parent);
      return false;
   }
   bool ok=true;
   for (size_t i=0;i<src->nodes;i++) {
      rr_compound_graph_t *dest=picked[i]?child:parent;
      dest->node[dest->nodes++]=src->node[i];
   }
   for (size_t i=0;i<src->ports;i++) {
      const port_t *p=&src->port[i];
      size_t j=0;
      while (j<src->nodes && strcmp(src->node[j].id,p->node)) j++;
      if (j==src->nodes) {
         ok=false;
         break;
      }
      rr_compound_graph_t *dest=picked[j]?child:parent;
      dest->port[dest->ports++]=*p;
   }
   /* Copy parent interface/property aliases that do not touch selection. */
   if (ok) {
      parent->bindings=src->bindings;
      memcpy(parent->binding,src->binding,sizeof(binding_t)*src->bindings);
      parent->properties=src->properties;
      memcpy(parent->property,src->property,sizeof(property_t)*src->properties);
      ok=rr_compound_graph_add_instance(parent,instance,definition) &&
         rr_compound_graph_set_position(parent,instance,x/count,y/count);
   }
   unsigned in_pin=0,out_pin=0;
   for (size_t i=0;ok && i<src->wires;i++) {
      const wire_t *w=&src->wire[i];
      size_t si=0,di=0;
      while (si<src->nodes && strcmp(src->node[si].id,w->src)) si++;
      while (di<src->nodes && strcmp(src->node[di].id,w->dst)) di++;
      if (si==src->nodes || di==src->nodes) {
         ok=false;
         break;
      }
      bool s=picked[si],d=picked[di];
      if (s && d) {
         child->wire[child->wires++]=*w;
      } else if (!s && !d) {
         parent->wire[parent->wires++]=*w;
      } else {
         char external[RR_COMPOUND_NAME_MAX];
         wire_t replaced=*w;
         if (!s) {
            /* Each crossing consumer gets one stable named input. */
            snprintf(external,sizeof(external),"in.%u",++in_pin);
            ok=rr_compound_graph_expose(child,cat,external,false,w->dst,w->in);
            if (ok) {
               put(replaced.dst,instance);
               put(replaced.in,external);
            }
         } else {
            /* Fan-out of one child output shares a single public output. */
            const char *existing=NULL;
            for (size_t j=0;j<child->bindings;j++) {
               const binding_t *b=&child->binding[j];
               if (b->output && !strcmp(b->node,w->src) && !strcmp(b->port,w->out)) {
                  existing=b->external; break;
               }
            }
            if (existing) put(external,existing);
            else {
               snprintf(external,sizeof(external),"out.%u",++out_pin);
               ok=rr_compound_graph_expose(child,cat,external,true,w->src,w->out);
            }
            if (ok) {
               put(replaced.src,instance);
               put(replaced.out,external);
            }
         }
         if (ok && parent->wires<MAX_WIRES) parent->wire[parent->wires++]=replaced;
         else ok=false;
      }
   }
   /* Shallow scratch catalog for validation only. It never owns the
    * referenced definitions and must be freed with free(), not catalog_free.
    * Committing the definition happens only after candidate parent passes. */
   rr_compound_catalog_t *scratch=ok?malloc(sizeof(*scratch)):NULL;
   if (ok && scratch) {
      *scratch=*cat;
      definition_t *d=&scratch->defs[scratch->count++];
      memset(d,0,sizeof(*d)); put(d->id,definition);
      d->revision=revision; d->graph=child;
      rr_compound_plan_t *plan=rr_compound_plan_build(scratch,parent,error,capacity);
      ok=plan!=NULL;
      rr_compound_plan_free(plan);
   } else ok=false;
   free(scratch);
   if (ok) ok=rr_compound_catalog_publish(cat,definition,revision,child,error,capacity);
   if (!ok) {
      rr_compound_graph_free(child); rr_compound_graph_free(parent);
      if (error && capacity && !*error)
         snprintf(error,capacity,"compound: collapse selection validation failed");
      return false;
   }
   rr_compound_graph_free(*graph);
   *graph=parent;
   return true;
}

/* Saved graph definitions are actual topology, not a UI layout snapshot.
 * The GKeyFile codec is deterministic, versioned and strictly bounded.
 * Forward references are allowed while loading; all are verified once
 * the complete catalog is staged. Nothing is mutated on parse failure. */
size_t rr_compound_catalog_definition_count(const rr_compound_catalog_t *cat) {
   return cat?cat->count:0;
}
const char *rr_compound_catalog_definition_at(const rr_compound_catalog_t *cat,size_t i) {
   return cat && i<cat->count?cat->defs[i].id:NULL;
}
void rr_compound_catalog_text_free(char *text) { g_free(text); }

static void key_group(char *dst,size_t cap,const char *kind,
                      size_t definition,size_t index) {
   if (!strcmp(kind,"definition")) g_snprintf(dst,cap,"definition.%zu",definition);
   else g_snprintf(dst,cap,"definition.%zu.%s.%zu",definition,kind,index);
}
char *rr_compound_catalog_format(const rr_compound_catalog_t *cat) {
   if (!cat || cat->count>MAX_DEFS) return NULL;
   GKeyFile *kf=g_key_file_new();
   g_key_file_set_integer(kf,"compound-catalog","format",1);
   g_key_file_set_integer(kf,"compound-catalog","definitions",(int)cat->count);
   for (size_t d=0;d<cat->count;d++) {
      const definition_t *def=&cat->defs[d];
      const rr_compound_graph_t *g=def->graph;
      if (!g || !name_ok(def->id,sizeof(def->id)) || !def->revision) goto bad;
      char group[96];
      key_group(group,sizeof(group),"definition",d,0);
      g_key_file_set_string(kf,group,"id",def->id);
      g_key_file_set_uint64(kf,group,"revision",def->revision);
      g_key_file_set_integer(kf,group,"page-type",(int)g->page_type);
      if (g->import_source[0])
         g_key_file_set_string(kf,group,"import-source",g->import_source);
      g_key_file_set_integer(kf,group,"nodes",(int)g->nodes);
      g_key_file_set_integer(kf,group,"ports",(int)g->ports);
      g_key_file_set_integer(kf,group,"wires",(int)g->wires);
      g_key_file_set_integer(kf,group,"bindings",(int)g->bindings);
      g_key_file_set_integer(kf,group,"properties",(int)g->properties);
      for (size_t i=0;i<g->nodes;i++) {
         const node_t *n=&g->node[i];
         key_group(group,sizeof(group),"node",d,i);
         g_key_file_set_string(kf,group,"id",n->id);
         g_key_file_set_boolean(kf,group,"compound",n->compound);
         g_key_file_set_string(kf,group,"plugin",n->plugin);
         g_key_file_set_string(kf,group,"provider",n->provider);
         g_key_file_set_string(kf,group,"definition",n->definition);
         if (n->label[0]) g_key_file_set_string(kf,group,"label",n->label);
         g_key_file_set_double(kf,group,"x",n->x);
         g_key_file_set_double(kf,group,"y",n->y);
      }
      for (size_t i=0;i<g->ports;i++) {
         const port_t *p=&g->port[i];
         key_group(group,sizeof(group),"port",d,i);
         g_key_file_set_string(kf,group,"node",p->node);
         g_key_file_set_string(kf,group,"id",p->id);
         g_key_file_set_uint64(kf,group,"type",p->type);
         g_key_file_set_uint64(kf,group,"rate",p->rate);
         g_key_file_set_boolean(kf,group,"output",p->output);
         g_key_file_set_boolean(kf,group,"mix",p->mix);
      }
      for (size_t i=0;i<g->wires;i++) {
         const wire_t *w=&g->wire[i];
         key_group(group,sizeof(group),"wire",d,i);
         g_key_file_set_string(kf,group,"source",w->src);
         g_key_file_set_string(kf,group,"output",w->out);
         g_key_file_set_string(kf,group,"target",w->dst);
         g_key_file_set_string(kf,group,"input",w->in);
      }
      for (size_t i=0;i<g->bindings;i++) {
         const binding_t *b=&g->binding[i];
         key_group(group,sizeof(group),"binding",d,i);
         g_key_file_set_string(kf,group,"external",b->external);
         g_key_file_set_string(kf,group,"node",b->node);
         g_key_file_set_string(kf,group,"port",b->port);
         g_key_file_set_uint64(kf,group,"type",b->type);
         g_key_file_set_uint64(kf,group,"rate",b->rate);
         g_key_file_set_boolean(kf,group,"output",b->output);
         g_key_file_set_boolean(kf,group,"mix",b->mix);
      }
      for (size_t i=0;i<g->properties;i++) {
         const property_t *p=&g->property[i];
         key_group(group,sizeof(group),"property",d,i);
         g_key_file_set_string(kf,group,"external",p->external);
         g_key_file_set_string(kf,group,"node",p->node);
         g_key_file_set_string(kf,group,"property",p->property);
      }
   }
   char *serialized=g_key_file_to_data(kf,NULL,NULL);
   g_key_file_unref(kf);
   return serialized;
bad:
   g_key_file_unref(kf);
   return NULL;
}
static bool codec_string(GKeyFile *kf,const char *group,const char *key,
                         char *dst,size_t size,bool allow_empty) {
   GError *e=NULL;
   gchar *s=g_key_file_get_string(kf,group,key,&e);
   bool valid=!e && s && strlen(s)<size && g_utf8_validate(s,-1,NULL) &&
              (allow_empty || name_ok(s,size));
   if (valid) put(dst,s);
   g_clear_error(&e);g_free(s);
   return valid;
}
static bool codec_flag(GKeyFile *kf,const char *group,const char *key,bool *value) {
   GError *e=NULL;
   gboolean v=g_key_file_get_boolean(kf,group,key,&e);
   bool ok=!e;
   if(ok) *value=!!v;
   g_clear_error(&e);
   return ok;
}
static bool codec_uint(GKeyFile *kf,const char *group,const char *key,uint64_t *value,
                       uint64_t maximum) {
   GError *e=NULL;
   guint64 v=g_key_file_get_uint64(kf,group,key,&e);
   bool ok=!e && v<=maximum;
   if(ok) *value=v;
   g_clear_error(&e);
   return ok;
}
static bool codec_double(GKeyFile *kf,const char *group,const char *key,double *value) {
   GError *e=NULL;
   double v=g_key_file_get_double(kf,group,key,&e);
   bool ok=!e && isfinite(v);
   if(ok) *value=v;
   g_clear_error(&e);
   return ok;
}
rr_compound_catalog_t *rr_compound_catalog_parse(const char *text,
   char *error,size_t capacity) {
   if (error && capacity) *error=0;
   if (!text || !*text || strlen(text)>524288) {
      if(error && capacity) snprintf(error,capacity,"compound: text length invalid");
      return NULL;
   }
   GKeyFile *kf=g_key_file_new();
   GError *e=NULL;
   rr_compound_catalog_t *cat=NULL;
   if (!g_key_file_load_from_data(kf,text,-1,G_KEY_FILE_NONE,&e)) goto bad;
   uint64_t n=0,version=0;
   if (!codec_uint(kf,"compound-catalog","format",&version,1) || version!=1 ||
       !codec_uint(kf,"compound-catalog","definitions",&n,MAX_DEFS)) goto bad;
   cat=rr_compound_catalog_new();
   if(!cat) goto bad;
   cat->count=(size_t)n;
   size_t expected_groups=1;
   for (size_t d=0;d<cat->count;d++) {
      definition_t *def=&cat->defs[d];
      char group[96];uint64_t value=0;
      key_group(group,sizeof(group),"definition",d,0);
      expected_groups++;
      if (!codec_string(kf,group,"id",def->id,sizeof(def->id),false) ||
          !codec_uint(kf,group,"revision",&def->revision,UINT64_MAX) ||
          !def->revision) goto bad;
      for (size_t j=0;j<d;j++)
         if (!strcmp(cat->defs[j].id,def->id)) goto bad;
      rr_compound_graph_t *g=def->graph=rr_compound_graph_new();
      if (!g) goto bad;
      /* Old catalogs without a page-type key remain ordinary Graph pages.
       * New catalogs persist the domain as part of the revisioned definition. */
      if (g_key_file_has_key(kf,group,"page-type",NULL)) {
         if (!codec_uint(kf,group,"page-type",&value,
                         RR_COMPOUND_PAGE_LV2)) goto bad;
         g->page_type=(rr_compound_page_type_t)value;
      }
      if (g_key_file_has_key(kf,group,"import-source",NULL)) {
         gchar *source=g_key_file_get_string(kf,group,"import-source",NULL);
         const bool imported=source &&
            rr_compound_graph_import_source_set(g,source);
         g_free(source);
         if(!imported) goto bad;
      }
#define READ_COUNT(member, limit) \
      do { if (!codec_uint(kf,group,#member,&value,(limit))) goto bad; \
           g->member=(size_t)value; expected_groups+=g->member; } while(0)
      READ_COUNT(nodes,MAX_NODES);
      READ_COUNT(ports,MAX_PORTS);
      READ_COUNT(wires,MAX_WIRES);
      READ_COUNT(bindings,MAX_BINDINGS);
      READ_COUNT(properties,MAX_PROPERTIES);
#undef READ_COUNT
      for (size_t i=0;i<g->nodes;i++) {
         node_t *v=&g->node[i];
         key_group(group,sizeof(group),"node",d,i);
         if (!codec_string(kf,group,"id",v->id,sizeof(v->id),false) ||
             !codec_flag(kf,group,"compound",&v->compound) ||
             !codec_string(kf,group,"plugin",v->plugin,sizeof(v->plugin),true) ||
             !codec_string(kf,group,"provider",v->provider,sizeof(v->provider),true) ||
             !codec_string(kf,group,"definition",v->definition,sizeof(v->definition),true) ||
             !codec_double(kf,group,"x",&v->x) ||
             !codec_double(kf,group,"y",&v->y) ||
             (v->compound ?
                  (g->page_type != RR_COMPOUND_PAGE_GRAPH ||
                   !name_ok(v->definition,sizeof(v->definition))) :
                  (!text_ok(v->plugin,sizeof(v->plugin)) ||
                   !name_ok(v->provider,sizeof(v->provider)) ||
                   !compound_provider_allowed(g->page_type,v->provider)))) goto bad;
         if (g_key_file_has_key(kf,group,"label",NULL)) {
            gchar *label=g_key_file_get_string(kf,group,"label",NULL);
            const bool ok=v->compound && label &&
               strlen(label)<sizeof(v->label) &&
               g_utf8_validate(label,-1,NULL);
            if (ok) strcpy(v->label,label);
            g_free(label);
            if (!ok) goto bad;
            for (const unsigned char *p=(const unsigned char *)v->label;*p;p++)
               if (*p<32 || *p==127) goto bad;
         }
         for (size_t j=0;j<i;j++) if (!strcmp(g->node[j].id,v->id)) goto bad;
      }
      for (size_t i=0;i<g->ports;i++) {
         port_t *p=&g->port[i];
         key_group(group,sizeof(group),"port",d,i);
         if (!codec_string(kf,group,"node",p->node,sizeof(p->node),false) ||
             !codec_string(kf,group,"id",p->id,sizeof(p->id),false) ||
             !codec_uint(kf,group,"type",&value,UINT32_MAX) || !value) goto bad;
         p->type=(uint32_t)value;
         if (!codec_uint(kf,group,"rate",&value,UINT32_MAX)) goto bad;
         p->rate=(uint32_t)value;
         if (!codec_flag(kf,group,"output",&p->output) ||
             !codec_flag(kf,group,"mix",&p->mix)) goto bad;
         const node_t *owner=node_find(g,p->node);
         if (!owner || owner->compound || (p->mix && p->output)) goto bad;
         for(size_t j=0;j<i;j++)
            if(!strcmp(g->port[j].node,p->node) && !strcmp(g->port[j].id,p->id)) goto bad;
      }
      for (size_t i=0;i<g->wires;i++) {
         wire_t *w=&g->wire[i];
         key_group(group,sizeof(group),"wire",d,i);
         if (!codec_string(kf,group,"source",w->src,sizeof(w->src),false) ||
             !codec_string(kf,group,"output",w->out,sizeof(w->out),false) ||
             !codec_string(kf,group,"target",w->dst,sizeof(w->dst),false) ||
             !codec_string(kf,group,"input",w->in,sizeof(w->in),false)) goto bad;
      }
      for (size_t i=0;i<g->bindings;i++) {
         binding_t *b=&g->binding[i];
         key_group(group,sizeof(group),"binding",d,i);
         if (!codec_string(kf,group,"external",b->external,sizeof(b->external),false) ||
             !codec_string(kf,group,"node",b->node,sizeof(b->node),false) ||
             !codec_string(kf,group,"port",b->port,sizeof(b->port),false) ||
             !codec_uint(kf,group,"type",&value,UINT32_MAX) || !value) goto bad;
         b->type=(uint32_t)value;
         if (!codec_uint(kf,group,"rate",&value,UINT32_MAX)) goto bad;
         b->rate=(uint32_t)value;
         if (!codec_flag(kf,group,"output",&b->output) ||
             !codec_flag(kf,group,"mix",&b->mix)) goto bad;
      }
      for (size_t i=0;i<g->properties;i++) {
         property_t *p=&g->property[i];
         key_group(group,sizeof(group),"property",d,i);
         if (!codec_string(kf,group,"external",p->external,sizeof(p->external),false) ||
             !codec_string(kf,group,"node",p->node,sizeof(p->node),false) ||
             !codec_string(kf,group,"property",p->property,sizeof(p->property),false)) goto bad;
         for (size_t j=0;j<i;j++) if (!strcmp(g->property[j].external,p->external)) goto bad;
      }
   }
   gsize group_count=0; gchar **groups=g_key_file_get_groups(kf,&group_count);
   g_strfreev(groups);
   if (group_count!=expected_groups) goto bad;
   /* Validating every definition as a root catches cycles, stale properties,
    * bad interfaces and typed/multiplicity errors across all dependencies. */
   for (size_t i=0;i<cat->count;i++) {
      rr_compound_graph_t *root=rr_compound_graph_new();
      bool ok=root && rr_compound_graph_add_instance(root,"validate",cat->defs[i].id);
      rr_compound_plan_t *plan=ok?rr_compound_plan_build(cat,root,error,capacity):NULL;
      rr_compound_graph_free(root);
      if (!plan) goto bad;
      rr_compound_plan_free(plan);
      if (cat->defs[i].graph->page_type != RR_COMPOUND_PAGE_GRAPH) {
         /* A host in the parent graph is deliberately opaque. Revalidate
          * its private worker graph during import, not just at publish. */
         plan=rr_compound_subprocess_plan_build(cat,cat->defs[i].id,error,capacity);
         if (!plan) goto bad;
         rr_compound_plan_free(plan);
      }
   }
   g_key_file_unref(kf);
   return cat;
bad:
   if(error && capacity && !*error)
      snprintf(error,capacity,"compound: invalid catalog syntax or topology");
   g_clear_error(&e);
   rr_compound_catalog_free(cat);
   g_key_file_unref(kf);
   return NULL;
}

/* Compile only graph-explicit GStreamer edges. Names in the saved graph
 * are stable IDs; generated aliases avoid collisions with Gst syntax. */
static void gst_generate_error(char *error,size_t capacity,const char *reason) {
   if(error && capacity) g_strlcpy(error,reason,capacity);
}
static bool gst_generate_identifier(const char *value,bool factory) {
   if(!value || !*value) return false;
   for(const unsigned char *p=(const unsigned char *)value;*p;p++) {
      if(g_ascii_isalnum(*p) || *p=='_' ||
         (factory && *p=='-')) continue;
      return false;
   }
   return true;
}
static size_t gst_generate_node_index(const rr_compound_plan_t *plan,
   const char *path) {
   for(size_t i=0;i<rr_compound_plan_node_count(plan);i++) {
      const rr_compound_plan_node_t *n=rr_compound_plan_node(plan,i);
      if(n && !strcmp(n->path,path)) return i;
   }
   return rr_compound_plan_node_count(plan);
}
/* A generated pad link must be backed by two explicitly declared sockets.
 * The graph compiler normally guarantees this, but validate again at the
 * serialization boundary before handing a launch string to fwdsp. */
static const rr_compound_plan_port_t *gst_generate_port(
   const rr_compound_plan_t *plan,const char *path,
   const char *pin,bool output) {
   for(size_t i=0;i<rr_compound_plan_port_count(plan);i++) {
      const rr_compound_plan_port_t *p=rr_compound_plan_port(plan,i);
      if(p && p->output==output && !strcmp(p->path,path) &&
         !strcmp(p->pin,pin)) return p;
   }
   return NULL;
}
bool rr_gst_pipeline_element_name(const rr_compound_plan_t *plan,
   const char *node_path,char *name,size_t capacity) {
   if(!plan || !node_path || !*node_path || !name || !capacity)
      return false;
   size_t found=gst_generate_node_index(plan,node_path);
   if(found==rr_compound_plan_node_count(plan)) return false;
   const rr_compound_plan_node_t *node=rr_compound_plan_node(plan,found);
   if(!node || node->page_type!=RR_COMPOUND_PAGE_GSTREAMER ||
      (!strcmp(node->provider,"gst") ?
         (node->page_type!=RR_COMPOUND_PAGE_GSTREAMER ||
          strncmp(node->plugin_id,"gst:",4)) :
       !strcmp(node->provider,"lv2") ?
         strncmp(node->plugin_id,"lv2:",4) : true) ||
      !gst_generate_identifier(node->plugin_id+4,true))
      return false;
   /* Duplicate qualified paths must never address an arbitrary worker. */
   for(size_t i=found+1;i<rr_compound_plan_node_count(plan);i++) {
      const rr_compound_plan_node_t *other=rr_compound_plan_node(plan,i);
      if(other && !strcmp(other->path,node_path)) return false;
   }
   int written=snprintf(name,capacity,"rrn%zu",found);
   return written>0 && (size_t)written<capacity;
}
char *rr_gst_pipeline_generate(const rr_compound_plan_t *plan,
   char *error,size_t capacity) {
   if(error && capacity) *error=0;
   const size_t count=rr_compound_plan_node_count(plan);
   const size_t wires=rr_compound_plan_wire_count(plan);
   if(!plan || !count || count>4096 || wires>16384) {
      gst_generate_error(error,capacity,"GStreamer: empty or oversized graph");
      return NULL;
   }
   for(size_t i=0;i<count;i++) {
      const rr_compound_plan_node_t *n=rr_compound_plan_node(plan,i);
      if(!n || n->page_type!=RR_COMPOUND_PAGE_GSTREAMER ||
         (!strcmp(n->provider,"gst") ?
             strncmp(n->plugin_id,"gst:",4) :
          !strcmp(n->provider,"lv2") ?
             strncmp(n->plugin_id,"lv2:",4) : true) ||
         !gst_generate_identifier(n->plugin_id+4,true)) {
         gst_generate_error(error,capacity,
            "GStreamer: graph contains unsupported provider or factory");
         return NULL;
      }
   }
   /* LV2 element names must already be resolved to GStreamer factories by
    * the host's registry; raw LV2 URIs cannot be inserted as launch text.
    * We do not insert a tee, audioconvert, resampler, queue, or ghost pad.
    * A fan-out must be represented by distinct pads on an explicit element.
    * GStreamer launch syntax cannot connect a single pad twice. */
   for(size_t i=0;i<wires;i++) {
      const rr_compound_plan_wire_t *w=rr_compound_plan_wire(plan,i);
      if(!w || !gst_generate_identifier(w->output,false) ||
         !gst_generate_identifier(w->input,false) ||
         gst_generate_node_index(plan,w->source)==count ||
         gst_generate_node_index(plan,w->target)==count) {
         gst_generate_error(error,capacity,
            "GStreamer: unresolved node or non-concrete pad identifier");
         return NULL;
      }
      const rr_compound_plan_port_t *src=gst_generate_port(
         plan,w->source,w->output,true);
      const rr_compound_plan_port_t *dst=gst_generate_port(
         plan,w->target,w->input,false);
      if(!src || !dst || !src->signal_type ||
         src->signal_type!=dst->signal_type ||
         w->signal_type!=src->signal_type ||
         (src->rate_hz && dst->rate_hz &&
          src->rate_hz!=dst->rate_hz) ||
         (w->rate_hz && src->rate_hz && w->rate_hz!=src->rate_hz) ||
         (w->rate_hz && dst->rate_hz && w->rate_hz!=dst->rate_hz)) {
         gst_generate_error(error,capacity,
            "GStreamer: undeclared pad, wrong direction, or incompatible signal clock");
         return NULL;
      }
      for(size_t j=0;j<i;j++) {
         const rr_compound_plan_wire_t *prior=rr_compound_plan_wire(plan,j);
         if((!strcmp(w->source,prior->source) &&
             !strcmp(w->output,prior->output)) ||
            (!strcmp(w->target,prior->target) &&
             !strcmp(w->input,prior->input))) {
            gst_generate_error(error,capacity,
               "GStreamer: a pad is wired more than once; add an explicit tee/mixer");
            return NULL;
         }
      }
   }
   GString *output=g_string_sized_new(count*48+wires*36);
   if(!output) {
      gst_generate_error(error,capacity,"GStreamer: out of memory");
      return NULL;
   }
   for(size_t i=0;i<count;i++) {
      const rr_compound_plan_node_t *n=rr_compound_plan_node(plan,i);
      g_string_append_printf(output,"%s name=rrn%zu ",
         n->plugin_id+4,i);
   }
   for(size_t i=0;i<wires;i++) {
      const rr_compound_plan_wire_t *w=rr_compound_plan_wire(plan,i);
      size_t from=gst_generate_node_index(plan,w->source);
      size_t to=gst_generate_node_index(plan,w->target);
      g_string_append_printf(output,"rrn%zu.%s ! rrn%zu.%s ",
         from,w->output,to,w->input);
   }
   g_strchomp(output->str);
   return g_string_free(output,FALSE);
}
