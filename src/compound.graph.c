// SPDX-License-Identifier: GPL-2.0-only
/* Provider-neutral hierarchical graph and execution-island planner. */
#include <librustyrig/compound.graph.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <math.h>

enum { MAX_DEFS=64, MAX_NODES=128, MAX_PORTS=512, MAX_WIRES=512,
       MAX_BINDINGS=128, MAX_PROPERTIES=128, PLAN_NODES=2048,
       PLAN_WIRES=4096, MAX_TARGETS=128 };
typedef struct {
   char id[RR_COMPOUND_NAME_MAX], plugin[160], provider[64], definition[RR_COMPOUND_NAME_MAX];
   bool compound;
   double x, y;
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
   size_t nodes, ports, wires, bindings, properties;
   node_t node[MAX_NODES];
   port_t port[MAX_PORTS];
   wire_t wire[MAX_WIRES];
   binding_t binding[MAX_BINDINGS];
   property_t property[MAX_PROPERTIES];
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
   size_t nodes, wires, islands;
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
      for (size_t i=0;i<d->graph->bindings;i++) {
         const binding_t *b=&d->graph->binding[i];
         if (!strcmp(b->external,port) && b->output==output) {
            *type=b->type; *rate=b->rate; *mix=b->mix;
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
      .compound=n->compound,.x=n->x,.y=n->y};
   return true;
}
bool rr_compound_graph_set_position(rr_compound_graph_t *g, const char *id, double x, double y) {
   if (!g || !isfinite(x) || !isfinite(y)) return false;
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
      for (size_t k=i+1;k<g->bindings;k++)
         if (!strcmp(b->external,g->binding[k].external) && !g->binding[k].mix)
            mix=false;
      *v=(rr_compound_interface_view_t){.id=b->external,.signal_type=b->type,
         .rate_hz=b->rate,.output=b->output,.allow_mix=mix};
      return true;
   }
   return false;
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
       !name_ok(provider,sizeof(g->node[0].provider)) || node_find(g,id)) return false;
   node_t *n=&g->node[g->nodes++];
   put(n->id,id); put(n->plugin,plugin); put(n->provider,provider);
   return true;
}
bool rr_compound_graph_add_instance(rr_compound_graph_t *g,
   const char *id, const char *definition_id) {
   if (!g || g->nodes==MAX_NODES || !name_ok(id,RR_COMPOUND_NAME_MAX) ||
       !name_ok(definition_id,RR_COMPOUND_NAME_MAX) || node_find(g,id)) return false;
   node_t *n=&g->node[g->nodes++];
   put(n->id,id); put(n->definition,definition_id); n->compound=true;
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
bool rr_compound_graph_expose_property(rr_compound_graph_t *g,
   const char *external, const char *node, const char *property) {
   if (!g || g->properties==MAX_PROPERTIES ||
       !name_ok(external,RR_COMPOUND_NAME_MAX) ||
       !name_ok(node,RR_COMPOUND_NAME_MAX) ||
       !name_ok(property,RR_COMPOUND_NAME_MAX) || !node_find(g,node)) return false;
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
   }
   rr_compound_plan_wire_t *w=&c->plan->wire[c->plan->wires++];
   put(w->source,src->path); put(w->output,src->port);
   put(w->target,dst->path); put(w->input,dst->port);
   w->signal_type=src->type; w->rate_hz=src->rate?src->rate:dst->rate;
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
         continue;
      }
      const definition_t *d=def_find(c->catalog,n->definition);
      if (!d) return fail(c,"compound: missing definition %s",n->definition);
      if (c->depth==RR_COMPOUND_MAX_DEPTH)
         return fail(c,"compound: nesting depth exceeded");
      for (size_t j=0;j<c->depth;j++) if (!strcmp(c->stack[j],d->id))
         return fail(c,"compound: recursive definition %s",d->id);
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
   if (!island && c->plan->nodes) { free(parent); return fail(c,"compound: out of memory"); }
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
   if (!cat || !root) { if (error && capacity) snprintf(error,capacity,"compound: missing catalog/root"); return NULL; }
   rr_compound_plan_t *plan=calloc(1,sizeof(*plan));
   if (!plan) { if (error && capacity) snprintf(error,capacity,"compound: out of memory"); return NULL; }
   compile_t c={.catalog=cat,.plan=plan,.error=error,.capacity=capacity};
   if (!compile_graph(&c,root,"") || !assign_islands(&c)) {
      free(plan); return NULL;
   }
   return plan;
}
void rr_compound_plan_free(rr_compound_plan_t *plan) { free(plan); }
size_t rr_compound_plan_node_count(const rr_compound_plan_t *plan) { return plan?plan->nodes:0; }
size_t rr_compound_plan_wire_count(const rr_compound_plan_t *plan) { return plan?plan->wires:0; }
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
   if (i==MAX_DEFS || (i<cat->count && cat->defs[i].revision>=revision)) return false;
   bool existing=i<cat->count;
   definition_t old=cat->defs[i];
   if (!existing) { cat->count++; put(cat->defs[i].id,id); }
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
   }
   if (!ok) {
      if (existing) cat->defs[i]=old;
      else { memset(&cat->defs[i],0,sizeof(cat->defs[i])); cat->count--; }
      return false;
   }
   if (existing && old.graph!=g) rr_compound_graph_free(old.graph);
   return true;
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
   if (!child || !parent) { rr_compound_graph_free(child); rr_compound_graph_free(parent); return false; }
   bool ok=true;
   for (size_t i=0;i<src->nodes;i++) {
      rr_compound_graph_t *dest=picked[i]?child:parent;
      dest->node[dest->nodes++]=src->node[i];
   }
   for (size_t i=0;i<src->ports;i++) {
      const port_t *p=&src->port[i];
      size_t j=0;
      while (j<src->nodes && strcmp(src->node[j].id,p->node)) j++;
      if (j==src->nodes) { ok=false; break; }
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
      if (si==src->nodes || di==src->nodes) { ok=false; break; }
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
            if (ok) { put(replaced.dst,instance); put(replaced.in,external); }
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
            if (ok) { put(replaced.src,instance); put(replaced.out,external); }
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
