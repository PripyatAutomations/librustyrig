// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/compound.graph.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define IQ 23u
#define AUDIO 24u
static rr_compound_graph_t *receiver(const rr_compound_catalog_t *cat) {
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(g);
   assert(rr_compound_graph_add_native(g,"xlator","gr:freq_xlating_fir","gr"));
   assert(rr_compound_graph_add_native(g,"demod","gr:complex_to_real","gr"));
   assert(rr_compound_graph_add_port(g,"xlator","in",IQ,48000,false,false));
   assert(rr_compound_graph_add_port(g,"xlator","out",IQ,48000,true,false));
   assert(rr_compound_graph_add_port(g,"demod","in",IQ,48000,false,false));
   assert(rr_compound_graph_add_port(g,"demod","out",AUDIO,48000,true,false));
   assert(rr_compound_graph_connect(g,cat,"xlator","out","demod","in"));
   assert(rr_compound_graph_expose(g,cat,"iq",false,"xlator","in"));
   assert(rr_compound_graph_expose(g,cat,"audio",true,"demod","out"));
   assert(rr_compound_graph_expose_property(g,"bandwidth","xlator","taps"));
   return g;
}
static rr_compound_graph_t *front(const rr_compound_catalog_t *cat) {
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(g && rr_compound_graph_add_instance(g,"inner","user.rx.ssb"));
   assert(rr_compound_graph_expose(g,cat,"iq",false,"inner","iq"));
   assert(rr_compound_graph_expose(g,cat,"audio",true,"inner","audio"));
   assert(rr_compound_graph_expose_property(g,"bandwidth","inner","bandwidth"));
   return g;
}
static rr_compound_graph_t *root(void) {
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(g);
   assert(rr_compound_graph_add_native(g,"sdr","rr:iq.source","gr"));
   assert(rr_compound_graph_add_port(g,"sdr","iq",IQ,48000,true,false));
   assert(rr_compound_graph_add_native(g,"speaker","rr:pcm.sink","rr-core"));
   assert(rr_compound_graph_add_port(g,"speaker","audio",AUDIO,48000,false,true));
   assert(rr_compound_graph_add_instance(g,"front","user.rx.wrap"));
   return g;
}
static const rr_compound_plan_node_t *find(const rr_compound_plan_t *p,const char *path) {
   for (size_t i=0;i<rr_compound_plan_node_count(p);i++) {
      const rr_compound_plan_node_t *n=rr_compound_plan_node(p,i);
      if (!strcmp(n->path,path)) return n;
   }
   return NULL;
}
int main(void) {
   char error[256]={0};
   rr_compound_catalog_t *cat=rr_compound_catalog_new();
   assert(cat);
   assert(rr_compound_catalog_publish(cat,"user.rx.ssb",1,receiver(cat),error,sizeof(error)));
   assert(rr_compound_catalog_revision(cat,"user.rx.ssb")==1);
   assert(rr_compound_catalog_publish(cat,"user.rx.wrap",1,front(cat),error,sizeof(error)));

   rr_compound_graph_t *g=root();
   assert(!rr_compound_graph_connect(g,cat,"sdr","iq","speaker","audio"));
   assert(rr_compound_graph_connect(g,cat,"sdr","iq","front","iq"));
   assert(rr_compound_graph_connect(g,cat,"front","audio","speaker","audio"));
   assert(!rr_compound_graph_connect(g,cat,"front","audio","speaker","audio"));

   rr_compound_plan_t *p=rr_compound_plan_build(cat,g,error,sizeof(error));
   if (!p) fprintf(stderr,"compile failed: %s\n",error);
   assert(p);
   assert(rr_compound_plan_node_count(p)==4);
   assert(rr_compound_plan_wire_count(p)==3);
   assert(rr_compound_plan_island_count(p)==2);
   const rr_compound_plan_node_t *source=find(p,"sdr");
   const rr_compound_plan_node_t *shift=find(p,"front/inner/xlator");
   const rr_compound_plan_node_t *demod=find(p,"front/inner/demod");
   const rr_compound_plan_node_t *sink=find(p,"speaker");
   assert(source && shift && demod && sink);
   assert(source->island==shift->island && shift->island==demod->island);
   assert(source->island!=sink->island);
   char path[RR_COMPOUND_PATH_MAX],property[RR_COMPOUND_NAME_MAX];
   assert(rr_compound_resolve_property(cat,g,"front","bandwidth",path,sizeof(path),
                                       property,sizeof(property)));
   assert(!strcmp(path,"front/inner/xlator") && !strcmp(property,"taps"));
   assert(!rr_compound_resolve_property(cat,g,"front","unknown",path,sizeof(path),
                                        property,sizeof(property)));
   rr_compound_plan_free(p);

   /* One definition can be reused twice, with unique native instance paths
    * while the connected GNU Radio portion remains one execution island. */
   rr_compound_graph_t *twice=rr_compound_graph_new();
   assert(twice);
   assert(rr_compound_graph_add_native(twice,"source","rr:iq.source","gr"));
   assert(rr_compound_graph_add_port(twice,"source","out",IQ,48000,true,false));
   assert(rr_compound_graph_add_native(twice,"mix","rr:mix","rr-core"));
   assert(rr_compound_graph_add_port(twice,"mix","in",AUDIO,48000,false,true));
   assert(rr_compound_graph_add_instance(twice,"a","user.rx.wrap"));
   assert(rr_compound_graph_add_instance(twice,"b","user.rx.wrap"));
   assert(rr_compound_graph_connect(twice,cat,"source","out","a","iq"));
   assert(rr_compound_graph_connect(twice,cat,"source","out","b","iq"));
   assert(rr_compound_graph_connect(twice,cat,"a","audio","mix","in"));
   assert(rr_compound_graph_connect(twice,cat,"b","audio","mix","in"));
   p=rr_compound_plan_build(cat,twice,error,sizeof(error));
   assert(p);
   assert(rr_compound_plan_node_count(p)==6);
   assert(rr_compound_plan_wire_count(p)==6);
   assert(rr_compound_plan_island_count(p)==2);
   assert(find(p,"a/inner/xlator") && find(p,"b/inner/xlator"));
   rr_compound_plan_free(p);
   rr_compound_graph_free(twice);

   /* Reject bad rates and unsupported/nonexistent public interfaces. */
   rr_compound_graph_t *bad=rr_compound_graph_new();
   assert(bad);
   assert(rr_compound_graph_add_native(bad,"wrong","rr:wrong","rr-core"));
   assert(rr_compound_graph_add_port(bad,"wrong","out",IQ,16000,true,false));
   assert(rr_compound_graph_add_instance(bad,"rx","user.rx.ssb"));
   assert(!rr_compound_graph_connect(bad,cat,"wrong","out","rx","iq"));
   rr_compound_graph_free(bad);

   /* Single external input can intentionally fan out to two child ports. */
   rr_compound_graph_t *fan=rr_compound_graph_new();
   assert(fan);
   for (unsigned i=0;i<2;i++) {
      const char *id=i?"right":"left";
      assert(rr_compound_graph_add_native(fan,id,"gr:tap","gr"));
      assert(rr_compound_graph_add_port(fan,id,"in",IQ,48000,false,false));
      assert(rr_compound_graph_expose(fan,cat,"iq",false,id,"in"));
   }
   assert(rr_compound_catalog_publish(cat,"user.rx.fanout",1,fan,error,sizeof(error)));
   rr_compound_graph_t *parent=rr_compound_graph_new();
   assert(parent);
   assert(rr_compound_graph_add_native(parent,"src","rr:iq","gr"));
   assert(rr_compound_graph_add_port(parent,"src","out",IQ,48000,true,false));
   assert(rr_compound_graph_add_instance(parent,"fan","user.rx.fanout"));
   assert(rr_compound_graph_connect(parent,cat,"src","out","fan","iq"));
   p=rr_compound_plan_build(cat,parent,error,sizeof(error));
   assert(p && rr_compound_plan_wire_count(p)==2);
   rr_compound_plan_free(p); rr_compound_graph_free(parent);

   /* Recursive definitions never publish, including indirect recursion. */
   rr_compound_graph_t *recursive=rr_compound_graph_new();
   assert(recursive && rr_compound_graph_add_instance(recursive,"again","user.rx.recursive"));
   assert(!rr_compound_catalog_publish(cat,"user.rx.recursive",1,recursive,error,sizeof(error)));
   assert(rr_compound_catalog_revision(cat,"user.rx.recursive")==0);
   rr_compound_graph_free(recursive);

   /* New definition revisions update every instance, preserving references. */
   assert(!rr_compound_catalog_publish(cat,"user.rx.ssb",1,receiver(cat),error,sizeof(error)));
   rr_compound_graph_t *v2=receiver(cat);
   assert(rr_compound_catalog_publish(cat,"user.rx.ssb",2,v2,error,sizeof(error)));
   assert(rr_compound_catalog_revision(cat,"user.rx.ssb")==2);
   p=rr_compound_plan_build(cat,g,error,sizeof(error));
   assert(p && rr_compound_plan_wire_count(p)==3);
   rr_compound_plan_free(p);
   rr_compound_graph_free(g);
   rr_compound_catalog_free(cat);
   puts("compound graph tests passed");
   return 0;
}
