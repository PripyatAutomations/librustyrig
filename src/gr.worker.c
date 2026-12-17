// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/gr.worker.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static void put16(uint8_t *p, uint16_t x) {
   p[0]=(uint8_t)x; p[1]=(uint8_t)(x>>8);
}
static void put32(uint8_t *p, uint32_t x) {
   for(unsigned i=0;i<4;i++) p[i]=(uint8_t)(x>>(8*i));
}
static void put64(uint8_t *p, uint64_t x) {
   for(unsigned i=0;i<8;i++) p[i]=(uint8_t)(x>>(8*i));
}
static uint16_t get16(const uint8_t *p) {
   return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1]<<8);
}
static uint32_t get32(const uint8_t *p) {
   uint32_t n=0;
   for(unsigned i=0;i<4;i++) n|=(uint32_t)p[i]<<(8*i);
   return n;
}
static uint64_t get64(const uint8_t *p) {
   uint64_t n=0;
   for(unsigned i=0;i<8;i++) n|=(uint64_t)p[i]<<(8*i);
   return n;
}
static bool frame_valid(const rr_gr_frame_t *f) {
   if(!f || f->kind<RR_GR_HELLO || f->kind>RR_GR_HEARTBEAT ||
      f->length>RR_GR_WIRE_MAX_PAYLOAD) return false;
   if(f->kind==RR_GR_DATA)
      return f->signal_type!=0 && f->rate_hz!=0 && f->length!=0 &&
             !(f->flags & (uint8_t)~RR_GR_DATA_DISCONTINUITY);
   if(f->flags || f->signal_type || f->rate_hz) return false;
   if((f->kind==RR_GR_HELLO || f->kind==RR_GR_ACTIVATE ||
       f->kind==RR_GR_STOP || f->kind==RR_GR_HEARTBEAT) && f->length)
      return false;
   if(f->kind==RR_GR_PREPARE && !f->length) return false;
   return true;
}
bool rr_gr_frame_encode(uint8_t dst[RR_GR_WIRE_HEADER_BYTES],
                        const rr_gr_frame_t *f) {
   if(!dst || !frame_valid(f)) return false;
   memcpy(dst,"RRGR",4);
   put16(dst+4,RR_GR_WIRE_VERSION);
   dst[6]=f->kind; dst[7]=f->flags;
   put32(dst+8,f->island); put32(dst+12,f->length);
   put64(dst+16,f->sequence);
   put32(dst+24,f->signal_type); put32(dst+28,f->rate_hz);
   return true;
}
bool rr_gr_frame_decode(rr_gr_frame_t *f,const uint8_t *src,size_t size) {
   if(!f || !src || size<RR_GR_WIRE_HEADER_BYTES ||
      memcmp(src,"RRGR",4) || get16(src+4)!=RR_GR_WIRE_VERSION) return false;
   rr_gr_frame_t tmp={.kind=src[6],.flags=src[7],
      .island=get32(src+8),.length=get32(src+12),
      .sequence=get64(src+16),.signal_type=get32(src+24),
      .rate_hz=get32(src+28)};
   if(!frame_valid(&tmp)) return false;
   *f=tmp;
   return true;
}

struct rr_gr_island {
   unsigned id;
   size_t nodes,wires,boundaries;
   rr_gr_island_node_t *node;
   rr_gr_island_wire_t *wire;
   rr_gr_island_boundary_t *boundary;
};
static void set_error(char *p,size_t cap,const char *message) {
   if(p && cap) snprintf(p,cap,"%s",message);
}
static const rr_compound_plan_node_t *find_node(const rr_compound_plan_t *p,
                                                 const char *path) {
   for(size_t i=0;i<rr_compound_plan_node_count(p);i++) {
      const rr_compound_plan_node_t *n=rr_compound_plan_node(p,i);
      if(n && !strcmp(n->path,path)) return n;
   }
   return NULL;
}
static bool is_gr(const rr_compound_plan_node_t *node,unsigned island) {
   return node && node->island==island && !strcmp(node->provider,"gr");
}
rr_gr_island_t *rr_gr_island_extract(const rr_compound_plan_t *plan,
   unsigned island,char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!plan || rr_compound_plan_node_count(plan)>RR_GR_ISLAND_MAX_WIRES ||
      rr_compound_plan_wire_count(plan)>RR_GR_ISLAND_MAX_WIRES) {
      set_error(error,capacity,"GNU Radio: missing or oversized native graph");
      return NULL;
   }
   rr_gr_island_t *g=calloc(1,sizeof(*g));
   if(!g) {set_error(error,capacity,"GNU Radio: out of memory");return NULL;}
   g->id=island;
   const size_t total_nodes=rr_compound_plan_node_count(plan);
   const size_t total_wires=rr_compound_plan_wire_count(plan);
   for(size_t i=0;i<total_nodes;i++)
      if(is_gr(rr_compound_plan_node(plan,i),island)) g->nodes++;
   if(!g->nodes || g->nodes>RR_GR_ISLAND_MAX_NODES) {
      set_error(error,capacity,"GNU Radio: invalid island or too many nodes");
      goto bad;
   }
   g->node=calloc(g->nodes,sizeof(*g->node));
   g->wire=calloc(total_wires?total_wires:1,sizeof(*g->wire));
   g->boundary=calloc(total_wires?total_wires:1,sizeof(*g->boundary));
   if(!g->node || !g->wire || !g->boundary) {
      set_error(error,capacity,"GNU Radio: out of memory");goto bad;
   }
   for(size_t i=0,j=0;i<total_nodes;i++) {
      const rr_compound_plan_node_t *n=rr_compound_plan_node(plan,i);
      if(!is_gr(n,island)) continue;
      if(!n->path[0] || !n->plugin_id[0]) {
         set_error(error,capacity,"GNU Radio: empty node identity or plugin");
         goto bad;
      }
      memcpy(g->node[j].path,n->path,sizeof(n->path));
      memcpy(g->node[j++].plugin_id,n->plugin_id,sizeof(n->plugin_id));
   }
   for(size_t i=0;i<total_wires;i++) {
      const rr_compound_plan_wire_t *w=rr_compound_plan_wire(plan,i);
      if(!w) {set_error(error,capacity,"GNU Radio: invalid wire");goto bad;}
      const rr_compound_plan_node_t *a=find_node(plan,w->source);
      const rr_compound_plan_node_t *b=find_node(plan,w->target);
      if(!a || !b) {
         set_error(error,capacity,"GNU Radio: wire endpoint missing");goto bad;
      }
      bool from=is_gr(a,island),to=is_gr(b,island);
      if(!from && !to) continue;
      if(!w->signal_type || !w->rate_hz || !w->output[0] || !w->input[0]) {
         set_error(error,capacity,"GNU Radio: boundary/wire needs explicit type and sample rate");
         goto bad;
      }
      if(from && to) {
         g->wire[g->wires++].wire=*w;
      } else {
         rr_gr_island_boundary_t *e=&g->boundary[g->boundaries++];
         const char *inside=to?w->target:w->source;
         const char *port=to?w->input:w->output;
         const char *outside=to?w->source:w->target;
         const char *other=to?w->output:w->input;
         memcpy(e->internal_path,inside,strlen(inside)+1);
         memcpy(e->internal_port,port,strlen(port)+1);
         memcpy(e->external_path,outside,strlen(outside)+1);
         memcpy(e->external_port,other,strlen(other)+1);
         e->signal_type=w->signal_type; e->rate_hz=w->rate_hz;
         e->input=to;
      }
   }
   return g;
bad:
   rr_gr_island_free(g);
   return NULL;
}
void rr_gr_island_free(rr_gr_island_t *g) {
   if(g) {free(g->node);free(g->wire);free(g->boundary);free(g);}
}
unsigned rr_gr_island_id(const rr_gr_island_t *g) {return g?g->id:0;}
size_t rr_gr_island_node_count(const rr_gr_island_t *g) {return g?g->nodes:0;}
size_t rr_gr_island_wire_count(const rr_gr_island_t *g) {return g?g->wires:0;}
size_t rr_gr_island_boundary_count(const rr_gr_island_t *g) {return g?g->boundaries:0;}
const rr_gr_island_node_t *rr_gr_island_node(const rr_gr_island_t *g,size_t i) {
   return g&&i<g->nodes?&g->node[i]:NULL;
}
const rr_gr_island_wire_t *rr_gr_island_wire(const rr_gr_island_t *g,size_t i) {
   return g&&i<g->wires?&g->wire[i]:NULL;
}
const rr_gr_island_boundary_t *rr_gr_island_boundary(const rr_gr_island_t *g,size_t i) {
   return g&&i<g->boundaries?&g->boundary[i]:NULL;
}
