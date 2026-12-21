// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/gr.worker.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_frames(void) {
   uint8_t buf[RR_GR_WIRE_HEADER_BYTES];
   rr_gr_frame_t f={.kind=RR_GR_DATA,.flags=RR_GR_DATA_DISCONTINUITY,
                    .island=0x01020304u,.length=4096,.sequence=0x1020304050607080ULL,
                    .signal_type=23,.rate_hz=48000},got={0};
   assert(rr_gr_frame_encode(buf,&f));
   assert(!memcmp(buf,"RRGR",4));
   assert(buf[8]==4 && buf[9]==3 && buf[10]==2 && buf[11]==1);
   assert(rr_gr_frame_decode(&got,buf,sizeof(buf)));
   assert(got.kind==f.kind && got.flags==f.flags && got.island==f.island &&
          got.length==f.length && got.sequence==f.sequence &&
          got.signal_type==f.signal_type && got.rate_hz==f.rate_hz);
   assert(!rr_gr_frame_decode(&got,buf,31));
   buf[4]=2;
   assert(!rr_gr_frame_decode(&got,buf,sizeof(buf)));
   buf[4]=RR_GR_WIRE_VERSION;
   buf[7]=2;
   assert(!rr_gr_frame_decode(&got,buf,sizeof(buf)));
   buf[7]=RR_GR_DATA_DISCONTINUITY;
   buf[12]=0xff;buf[13]=0xff;buf[14]=0xff;buf[15]=0xff;
   assert(!rr_gr_frame_decode(&got,buf,sizeof(buf)));
   f.length=0;
   assert(!rr_gr_frame_encode(buf,&f));
   f=(rr_gr_frame_t){.kind=RR_GR_PREPARE,.length=128,.island=7};
   assert(rr_gr_frame_encode(buf,&f));
   assert(rr_gr_frame_decode(&got,buf,sizeof(buf)) && got.kind==RR_GR_PREPARE);
   f.rate_hz=16000;
   assert(!rr_gr_frame_encode(buf,&f));
   f=(rr_gr_frame_t){.kind=RR_GR_STOP,.island=7};
   assert(rr_gr_frame_encode(buf,&f));
   assert(rr_gr_frame_decode(&got,buf,sizeof(buf)));
}
static void port(rr_compound_graph_t *g,const char *n,const char *p,
                 unsigned type,bool out) {
   assert(rr_compound_graph_add_port(g,n,p,type,48000,out,false));
}
int main(void) {
   test_frames();
   char err[256]={0};
   rr_compound_catalog_t *cat=rr_compound_catalog_new();
   rr_compound_graph_t *graph=rr_compound_graph_new();
   assert(cat && graph);
   /* GNU Radio primitives belong exclusively to a GNU Radio page. The
    * ordinary graph hosts this page as an opaque compound subprocess;
    * its public boundary pins are not executable native worker wires. */
   assert(!rr_compound_graph_add_native(graph,"filter","gr:freq_xlating_fir","gr"));
   assert(rr_compound_graph_set_page_type(graph,RR_COMPOUND_PAGE_GNURADIO));
   assert(rr_compound_graph_add_native(graph,"filter","gr:freq_xlating_fir","gr"));
   assert(rr_compound_graph_add_native(graph,"am","gr:am_demod","gr"));
   assert(!rr_compound_graph_add_native(graph,"speaker","rr-core:audio.sink","rr-core"));
   port(graph,"filter","in",23,false);
   port(graph,"filter","out",23,true);
   port(graph,"am","in",23,false);
   port(graph,"am","out",24,true);
   assert(rr_compound_graph_connect(graph,cat,"filter","out","am","in"));
   assert(rr_compound_graph_expose(graph,cat,"iq",false,"filter","in"));
   assert(rr_compound_graph_expose(graph,cat,"audio",true,"am","out"));
   /* Publish the typed page and compile through the worker-domain API. */
   assert(rr_compound_catalog_publish(cat,"user.gr.am",1,graph,err,sizeof(err)));
   rr_compound_plan_t *plan=rr_compound_subprocess_plan_build(cat,"user.gr.am",err,sizeof(err));
   assert(plan);
   unsigned id=0;
   bool found=false;
   for(size_t j=0;j<rr_compound_plan_node_count(plan);j++) {
      const rr_compound_plan_node_t *n=rr_compound_plan_node(plan,j);
      if (!strcmp(n->path,"filter")) {
         id=n->island;
         found=true;
      }
   }
   assert(found);
   rr_gr_island_t *island=rr_gr_island_extract(plan,id,err,sizeof(err));
   if(!island) fprintf(stderr,"GNU Radio extract: %s\n",err);
   assert(island && rr_gr_island_id(island)==id);
   assert(rr_gr_island_node_count(island)==2);
   assert(rr_gr_island_wire_count(island)==1);
   assert(rr_gr_island_boundary_count(island)==0);
   const rr_gr_island_wire_t *wire=rr_gr_island_wire(island,0);
   assert(wire && !strcmp(wire->wire.source,"filter") &&
          !strcmp(wire->wire.target,"am"));
   /* Page interface bindings are transport boundaries, not direct edges
    * to external rr-core nodes inside the worker island. */
   assert(!rr_gr_island_boundary(island,0));
   assert(!rr_gr_island_node(island,2));
   size_t length=rr_gr_island_manifest_size(island);
   assert(length>20 && length<RR_GR_WIRE_MAX_PAYLOAD);
   uint8_t *encoded=malloc(length+1);
   assert(encoded && !rr_gr_island_manifest_encode(island,encoded,length-1));
   assert(rr_gr_island_manifest_encode(island,encoded,length));
   assert(!memcmp(encoded,"RRGI",4));
   rr_gr_island_t *decoded=rr_gr_island_manifest_decode(encoded,length,err,sizeof(err));
   assert(decoded && rr_gr_island_id(decoded)==id);
   assert(rr_gr_island_node_count(decoded)==2 &&
          rr_gr_island_wire_count(decoded)==1 &&
          rr_gr_island_boundary_count(decoded)==0);
   assert(rr_gr_island_manifest_size(decoded)==length);
   uint8_t *again=malloc(length);
   assert(again && rr_gr_island_manifest_encode(decoded,again,length) &&
          !memcmp(again,encoded,length));
   free(again);
   rr_gr_island_free(decoded);

   /* Malformed payloads must fail before worker plugin instantiation. */
   assert(!rr_gr_island_manifest_decode(encoded,length-1,err,sizeof(err)));
   assert(!rr_gr_island_manifest_decode(encoded,length+1,err,sizeof(err)));
   encoded[4]=2;
   assert(!rr_gr_island_manifest_decode(encoded,length,err,sizeof(err)));
   encoded[4]=RR_GR_MANIFEST_VERSION;
   encoded[6]=1; /* unsupported header flags */
   assert(!rr_gr_island_manifest_decode(encoded,length,err,sizeof(err)));
   encoded[6]=0;
   encoded[20]=0xff;encoded[21]=0xff; /* oversized first identity */
   assert(!rr_gr_island_manifest_decode(encoded,length,err,sizeof(err)));
   free(encoded);
   rr_gr_island_free(island);
   assert(!rr_gr_island_extract(plan,999999u,err,sizeof(err)));
   rr_compound_plan_free(plan);
   /* Publish transfers graph ownership to the catalog. */
   rr_compound_catalog_free(cat);
   puts("PASS: typed GNU Radio page/island, manifest validation and LE worker frames");
   return 0;
}
