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
   if (!g) {
      set_error(error,capacity,"GNU Radio: out of memory");
      return NULL;
   }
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
      if (!w) {
         set_error(error,capacity,"GNU Radio: invalid wire");
         goto bad;
      }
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
   if (g) {
      free(g->node);
      free(g->wire);
      free(g->boundary);
      free(g);
   }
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

/* Native control manifest for an already validated island. It carries only
 * descriptors; no shell command, executable path, device permission or
 * worker activation is implied by a successful decode. */
#define MANIFEST_HEADER 20u
typedef struct { uint8_t *p; size_t left; } manifest_writer_t;
typedef struct { const uint8_t *p; size_t left; } manifest_reader_t;
static bool mwrite(manifest_writer_t *w,const void *p,size_t n) {
   if(n>w->left) return false;
   memcpy(w->p,p,n);w->p+=n;w->left-=n;return true;
}
static bool mread(manifest_reader_t *r,void *p,size_t n) {
   if(n>r->left) return false;
   memcpy(p,r->p,n);r->p+=n;r->left-=n;return true;
}
static bool mwrite_u16(manifest_writer_t *w,uint16_t n) {
   uint8_t b[2];put16(b,n);return mwrite(w,b,2);
}
static bool mwrite_u32(manifest_writer_t *w,uint32_t n) {
   uint8_t b[4];put32(b,n);return mwrite(w,b,4);
}
static bool mread_u16(manifest_reader_t *r,uint16_t *n) {
   uint8_t b[2];if(!mread(r,b,2))return false;*n=get16(b);return true;
}
static bool mread_u32(manifest_reader_t *r,uint32_t *n) {
   uint8_t b[4];if(!mread(r,b,4))return false;*n=get32(b);return true;
}
static size_t mtext_size(const char *s,size_t capacity) {
   if(!s) return 0;
   size_t n=0;
   while(n<capacity && s[n]) {
      if((unsigned char)s[n]<0x21 || (unsigned char)s[n]>0x7e)
         return 0;
      n++;
   }
   return n && n<capacity && n<=UINT16_MAX?n+2:0;
}
static bool mtext_write(manifest_writer_t *w,const char *s,size_t capacity) {
   size_t n=mtext_size(s,capacity);
   return n && mwrite_u16(w,(uint16_t)(n-2)) &&
      mwrite(w,s,n-2);
}
static bool mtext_read(manifest_reader_t *r,char *s,size_t capacity) {
   uint16_t n=0;
   if(!mread_u16(r,&n) || !n || n>=capacity || n>r->left) return false;
   /* Identity fields are restricted to printable 7-bit strings at this
    * boundary. Unicode presentation labels belong to the higher-level
    * property system, never executable worker node identities. */
   for(size_t i=0;i<n;i++)
      if(r->p[i]<0x21 || r->p[i]>0x7e) return false;
   if(!mread(r,s,n)) return false;
   s[n]=0;
   return true;
}
static size_t manifest_string_bytes(const char *a,size_t ac,
    const char *b,size_t bc,const char *c,size_t cc,
    const char *d,size_t dc) {
   size_t n=mtext_size(a,ac),m=mtext_size(b,bc);
   if(!n||!m) return 0;
   n+=m;
   if(c) {
      m=mtext_size(c,cc);
      if(!m) return 0;
      n+=m;
   }
   if(d) {
      m=mtext_size(d,dc);
      if(!m) return 0;
      n+=m;
   }
   return n;
}
size_t rr_gr_island_manifest_size(const rr_gr_island_t *g) {
   if(!g || !g->nodes || g->nodes>RR_GR_ISLAND_MAX_NODES ||
      g->wires>RR_GR_ISLAND_MAX_WIRES ||
      g->boundaries>RR_GR_ISLAND_MAX_WIRES) return 0;
   size_t n=MANIFEST_HEADER;
   for(size_t i=0;i<g->nodes;i++) {
      size_t x=manifest_string_bytes(g->node[i].path,
         sizeof(g->node[i].path),g->node[i].plugin_id,
         sizeof(g->node[i].plugin_id),NULL,0,NULL,0);
      if(!x) return 0;
      n+=x;
   }
   for(size_t i=0;i<g->wires;i++) {
      const rr_compound_plan_wire_t *w=&g->wire[i].wire;
      size_t x=manifest_string_bytes(w->source,sizeof(w->source),
                                    w->output,sizeof(w->output),
                                    w->target,sizeof(w->target),
                                    w->input,sizeof(w->input));
      if(!x || !w->signal_type || !w->rate_hz) return 0;
      n+=x+8;
   }
   for(size_t i=0;i<g->boundaries;i++) {
      const rr_gr_island_boundary_t *b=&g->boundary[i];
      size_t x=manifest_string_bytes(b->internal_path,sizeof(b->internal_path),
                 b->internal_port,sizeof(b->internal_port),
                 b->external_path,sizeof(b->external_path),
                 b->external_port,sizeof(b->external_port));
      if(!x || !b->signal_type || !b->rate_hz) return 0;
      n+=x+12;
   }
   return n<=RR_GR_WIRE_MAX_PAYLOAD?n:0;
}
bool rr_gr_island_manifest_encode(const rr_gr_island_t *g,
                                  uint8_t *out,size_t capacity) {
   size_t total=rr_gr_island_manifest_size(g);
   if(!total || !out || capacity<total) return false;
   manifest_writer_t w={out,total};
   if(!mwrite(&w,"RRGI",4) || !mwrite_u16(&w,RR_GR_MANIFEST_VERSION) ||
      !mwrite_u16(&w,0) || !mwrite_u32(&w,g->id) ||
      !mwrite_u16(&w,(uint16_t)g->nodes) ||
      !mwrite_u16(&w,(uint16_t)g->wires) ||
      !mwrite_u16(&w,(uint16_t)g->boundaries) ||
      !mwrite_u16(&w,0)) return false;
   for(size_t i=0;i<g->nodes;i++) {
      if(!mtext_write(&w,g->node[i].path,sizeof(g->node[i].path)) ||
         !mtext_write(&w,g->node[i].plugin_id,sizeof(g->node[i].plugin_id)))
         return false;
   }
   for(size_t i=0;i<g->wires;i++) {
      const rr_compound_plan_wire_t *e=&g->wire[i].wire;
      if(!mtext_write(&w,e->source,sizeof(e->source)) ||
         !mtext_write(&w,e->output,sizeof(e->output)) ||
         !mtext_write(&w,e->target,sizeof(e->target)) ||
         !mtext_write(&w,e->input,sizeof(e->input)) ||
         !mwrite_u32(&w,e->signal_type) || !mwrite_u32(&w,e->rate_hz))
         return false;
   }
   for(size_t i=0;i<g->boundaries;i++) {
      const rr_gr_island_boundary_t *b=&g->boundary[i];
      const uint8_t flags[4]={b->input?1u:0u,0,0,0};
      if(!mtext_write(&w,b->internal_path,sizeof(b->internal_path)) ||
         !mtext_write(&w,b->internal_port,sizeof(b->internal_port)) ||
         !mtext_write(&w,b->external_path,sizeof(b->external_path)) ||
         !mtext_write(&w,b->external_port,sizeof(b->external_port)) ||
         !mwrite_u32(&w,b->signal_type) ||
         !mwrite_u32(&w,b->rate_hz) || !mwrite(&w,flags,4))
         return false;
   }
   return w.left==0;
}
static bool manifest_has_node(const rr_gr_island_t *g,const char *path) {
   for(size_t i=0;i<g->nodes;i++)
      if(!strcmp(g->node[i].path,path))return true;
   return false;
}
rr_gr_island_t *rr_gr_island_manifest_decode(const uint8_t *buf,size_t size,
                                              char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!buf || size<MANIFEST_HEADER || size>RR_GR_WIRE_MAX_PAYLOAD ||
      memcmp(buf,"RRGI",4)) {
      set_error(error,capacity,"GNU Radio: invalid manifest header");
      return NULL;
   }
   manifest_reader_t r={buf+4,size-4};
   uint16_t version=0,flags=0,nodes=0,wires=0,boundaries=0,reserved=0;
   uint32_t island=0;
   if(!mread_u16(&r,&version) || !mread_u16(&r,&flags) ||
      !mread_u32(&r,&island) || !mread_u16(&r,&nodes) ||
      !mread_u16(&r,&wires) || !mread_u16(&r,&boundaries) ||
      !mread_u16(&r,&reserved) ||
      version!=RR_GR_MANIFEST_VERSION || flags || reserved ||
      !nodes || nodes>RR_GR_ISLAND_MAX_NODES ||
      wires>RR_GR_ISLAND_MAX_WIRES ||
      boundaries>RR_GR_ISLAND_MAX_WIRES) {
      set_error(error,capacity,"GNU Radio: unsupported or oversized manifest");
      return NULL;
   }
   rr_gr_island_t *g=calloc(1,sizeof(*g));
   if (!g) {
      set_error(error,capacity,"GNU Radio: out of memory");
      return NULL;
   }
   g->id=island;g->nodes=nodes;g->wires=wires;g->boundaries=boundaries;
   g->node=calloc(nodes,sizeof(*g->node));
   g->wire=calloc(wires?wires:1,sizeof(*g->wire));
   g->boundary=calloc(boundaries?boundaries:1,sizeof(*g->boundary));
   if(!g->node||!g->wire||!g->boundary) goto bad;
   for(size_t i=0;i<nodes;i++) {
      if(!mtext_read(&r,g->node[i].path,sizeof(g->node[i].path)) ||
         !mtext_read(&r,g->node[i].plugin_id,sizeof(g->node[i].plugin_id)) ||
         strncmp(g->node[i].plugin_id,"gr:",3)) goto bad;
      for(size_t j=0;j<i;j++)
         if(!strcmp(g->node[i].path,g->node[j].path)) goto bad;
   }
   for(size_t i=0;i<wires;i++) {
      rr_compound_plan_wire_t *w=&g->wire[i].wire;
      if(!mtext_read(&r,w->source,sizeof(w->source)) ||
         !mtext_read(&r,w->output,sizeof(w->output)) ||
         !mtext_read(&r,w->target,sizeof(w->target)) ||
         !mtext_read(&r,w->input,sizeof(w->input)) ||
         !mread_u32(&r,&w->signal_type) || !mread_u32(&r,&w->rate_hz) ||
         !w->signal_type || !w->rate_hz ||
         !manifest_has_node(g,w->source) || !manifest_has_node(g,w->target))
         goto bad;
   }
   for(size_t i=0;i<boundaries;i++) {
      rr_gr_island_boundary_t *b=&g->boundary[i];
      uint8_t direction[4];
      if(!mtext_read(&r,b->internal_path,sizeof(b->internal_path)) ||
         !mtext_read(&r,b->internal_port,sizeof(b->internal_port)) ||
         !mtext_read(&r,b->external_path,sizeof(b->external_path)) ||
         !mtext_read(&r,b->external_port,sizeof(b->external_port)) ||
         !mread_u32(&r,&b->signal_type) || !mread_u32(&r,&b->rate_hz) ||
         !mread(&r,direction,4) ||
         (direction[0]!=0 && direction[0]!=1) ||
         direction[1] || direction[2] || direction[3] ||
         !b->signal_type || !b->rate_hz ||
         !manifest_has_node(g,b->internal_path))
         goto bad;
      b->input=direction[0]!=0;
   }
   if(r.left) goto bad;
   return g;
bad:
   set_error(error,capacity,"GNU Radio: malformed or untrusted island manifest");
   rr_gr_island_free(g);
   return NULL;
}
