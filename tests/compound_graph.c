// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/compound.graph.h>
#include <glib.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define IQ 23u
#define AUDIO 24u
static rr_compound_graph_t *receiver(const rr_compound_catalog_t *cat) {
   rr_compound_graph_t *g=rr_compound_graph_new();
   assert(g);
   assert(rr_compound_graph_add_native(g,"xlator","iq:freq_xlating_fir","iq-core"));
   assert(rr_compound_graph_add_native(g,"demod","iq:complex_to_real","iq-core"));
   assert(rr_compound_graph_add_port(g,"xlator","in",IQ,48000,false,false));
   assert(rr_compound_graph_add_port(g,"xlator","out",IQ,48000,true,false));
   assert(rr_compound_graph_add_port(g,"demod","in",IQ,48000,false,false));
   assert(rr_compound_graph_add_port(g,"demod","out",AUDIO,48000,true,false));
   assert(rr_compound_graph_connect(g,cat,"xlator","out","demod","in"));
   assert(rr_compound_graph_disconnect(g,"xlator","out","demod","in"));
   assert(!rr_compound_graph_disconnect(g,"xlator","out","demod","in"));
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
   assert(rr_compound_graph_add_native(g,"sdr","rr:iq.source","iq-core"));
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
   /* Each specialized page is one subprocess island. No native Gst/GR
    * primitive can appear on a normal graph or the opposite DSP page. */
   rr_compound_graph_t *domain=rr_compound_graph_new();
   assert(domain && rr_compound_graph_page_type(domain)==RR_COMPOUND_PAGE_GRAPH);
   assert(!rr_compound_graph_add_native(domain,"gst0","gst:volume","gst"));
   assert(!rr_compound_graph_add_native(domain,"gr0","gr:filter","gr"));
   assert(!rr_compound_graph_add_native(domain,"lv20","lv2:effect","lv2"));
   assert(rr_compound_graph_set_page_type(domain,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(domain,"gst0","gst:volume","gst"));
   assert(rr_compound_graph_add_native(domain,"lv20","lv2:calf-sourceforge-net-plugins-compressor","lv2"));
   assert(!rr_compound_graph_add_native(domain,"gr0","gr:filter","gr"));
   assert(!rr_compound_graph_set_page_type(domain,RR_COMPOUND_PAGE_GRAPH));
   rr_compound_graph_free(domain);
   domain=rr_compound_graph_new();
   assert(domain && rr_compound_graph_set_page_type(domain,RR_COMPOUND_PAGE_GNURADIO));
   assert(rr_compound_graph_add_native(domain,"filter","gr:filter","gr"));
   assert(!rr_compound_graph_add_native(domain,"gst0","gst:volume","gst"));
   rr_compound_graph_free(domain);
   domain=rr_compound_graph_new();
   assert(domain && rr_compound_graph_set_page_type(domain,RR_COMPOUND_PAGE_LV2));
   assert(rr_compound_graph_add_native(domain,"plugin","urn:example:effect","lv2"));
   assert(!rr_compound_graph_add_native(domain,"gst0","gst:volume","gst"));
   /* An existing LV2-only definition can migrate into a Gst execution
    * page without changing its native LV2 nodes or stored control aliases. */
   assert(rr_compound_graph_set_page_type(domain,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(domain,"gst0","gst:volume","gst"));
   rr_compound_graph_free(domain);
   rr_compound_catalog_t *cat=rr_compound_catalog_new();
   assert(cat);
   /* A specialized definition is reusable, but each insertion is a
    * separate opaque worker host with its own instance-qualified path.
    * Merely sharing the definition does not merge process state. */
   rr_compound_graph_t *gstdef=rr_compound_graph_new();
   assert(gstdef && rr_compound_graph_set_page_type(gstdef,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(gstdef,"gain","volume","gst"));
   assert(rr_compound_graph_import_source_set(gstdef,
      "appsrc name=rx-src ! volume ! appsink name=hub-sink"));
   assert(!rr_compound_graph_import_source_set(gstdef,"bad\nnewline"));
   assert(rr_compound_catalog_publish(cat,"user.fx.gain",1,gstdef,error,sizeof(error)));
   rr_compound_graph_t *two_hosts=rr_compound_graph_new();
   assert(two_hosts && rr_compound_graph_add_instance(two_hosts,"instance0","user.fx.gain"));
   assert(rr_compound_graph_add_instance(two_hosts,"instance1","user.fx.gain"));
   assert(rr_compound_graph_set_instance_label(two_hosts,"instance0","RX Filter A"));
   assert(rr_compound_graph_set_instance_label(two_hosts,"instance1","RX Filter B"));
   rr_compound_node_view_t face0={0},face1={0};
   assert(rr_compound_graph_node_at(two_hosts,0,&face0));
   assert(rr_compound_graph_node_at(two_hosts,1,&face1));
   assert(!strcmp(face0.label,"RX Filter A") &&
          !strcmp(face1.label,"RX Filter B"));
   assert(rr_compound_graph_set_instance_label(two_hosts,"instance0","Front End"));
   assert(!strcmp(face1.label,"RX Filter B"));
   assert(!rr_compound_graph_set_instance_label(two_hosts,"missing","Bad"));
   assert(!rr_compound_graph_set_instance_label(two_hosts,"instance0","Bad\nLabel"));
   rr_compound_plan_t *hosts=rr_compound_plan_build(cat,two_hosts,error,sizeof(error));
   assert(hosts && rr_compound_plan_node_count(hosts)==2);
   const rr_compound_plan_node_t *host0=rr_compound_plan_node(hosts,0);
   const rr_compound_plan_node_t *host1=rr_compound_plan_node(hosts,1);
   assert(host0 && host1 && strcmp(host0->path,host1->path));
   assert(!strcmp(host0->provider,"gst-host") && !strcmp(host1->provider,"gst-host"));
   assert(host0->definition_revision==1 && host1->definition_revision==1);
   rr_compound_plan_free(hosts);
   rr_compound_graph_free(two_hosts);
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
   assert(rr_compound_graph_add_native(twice,"source","rr:iq.source","iq-core"));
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
      assert(rr_compound_graph_add_native(fan,id,"iq:tap","iq-core"));
      assert(rr_compound_graph_add_port(fan,id,"in",IQ,48000,false,false));
      assert(rr_compound_graph_expose(fan,cat,"iq",false,id,"in"));
   }
   /* Inside-only interface removal respects fan-out and cannot mutate an
    * outside placement. The shared input remains until its last binding. */
   rr_compound_graph_t *fan_edit=rr_compound_graph_clone(fan);
   assert(fan_edit && rr_compound_graph_interface_count(fan_edit)==1);
   assert(rr_compound_graph_unexpose(fan_edit,"iq",false,"left","in"));
   assert(rr_compound_graph_interface_count(fan_edit)==1);
   assert(!rr_compound_graph_unexpose(fan_edit,"iq",false,"left","in"));
   assert(rr_compound_graph_unexpose(fan_edit,"iq",false,"right","in"));
   assert(rr_compound_graph_interface_count(fan_edit)==0);
   rr_compound_graph_free(fan_edit);
   assert(rr_compound_catalog_publish(cat,"user.rx.fanout",1,fan,error,sizeof(error)));
   rr_compound_graph_t *parent=rr_compound_graph_new();
   assert(parent);
   assert(rr_compound_graph_add_native(parent,"src","rr:iq","iq-core"));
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

   /* Collapse selection with crossing IQ/audio wires and no hidden bridges.
    * Failed selections must not mutate the parent or publish definitions. */
   rr_compound_graph_t *flat=rr_compound_graph_new();
   assert(flat);
   assert(rr_compound_graph_add_native(flat,"source","rr:source","iq-core"));
   assert(rr_compound_graph_add_native(flat,"shift","rr:shift","iq-core"));
   assert(rr_compound_graph_add_native(flat,"detect","rr:detect","iq-core"));
   assert(rr_compound_graph_add_native(flat,"sink","rr:out","rr-core"));
   assert(rr_compound_graph_add_port(flat,"source","out",IQ,48000,true,false));
   assert(rr_compound_graph_add_port(flat,"shift","in",IQ,48000,false,false));
   assert(rr_compound_graph_add_port(flat,"shift","out",IQ,48000,true,false));
   assert(rr_compound_graph_add_port(flat,"detect","in",IQ,48000,false,false));
   assert(rr_compound_graph_add_port(flat,"detect","out",AUDIO,48000,true,false));
   assert(rr_compound_graph_add_port(flat,"sink","in",AUDIO,48000,false,false));
   assert(rr_compound_graph_set_position(flat,"shift",20,30));
   assert(rr_compound_graph_set_position(flat,"detect",40,50));
   assert(rr_compound_graph_connect(flat,cat,"source","out","shift","in"));
   assert(rr_compound_graph_connect(flat,cat,"shift","out","detect","in"));
   assert(rr_compound_graph_connect(flat,cat,"detect","out","sink","in"));
   const char *bad_selection[]={"missing"};
   rr_compound_graph_t *original=flat;
   assert(!rr_compound_graph_collapse_selection(cat,&flat,bad_selection,1,
         "user.rx.invalid","rx",1,error,sizeof(error)));
   assert(flat==original && rr_compound_catalog_revision(cat,"user.rx.invalid")==0);
   const char *selection[]={"shift","detect"};
   assert(rr_compound_graph_collapse_selection(cat,&flat,selection,2,
         "user.rx.collapsed","rx",1,error,sizeof(error)));
   assert(flat!=original && rr_compound_graph_node_count(flat)==3);
   const rr_compound_graph_t *inside=rr_compound_catalog_graph(cat,"user.rx.collapsed");
   assert(inside && rr_compound_graph_node_count(inside)==2);
   assert(rr_compound_graph_interface_count(inside)==2);
   rr_compound_interface_view_t iface;
   assert(rr_compound_graph_interface_at(inside,0,&iface));
   assert(!strcmp(iface.id,"in.1") && !iface.output && iface.signal_type==IQ);
   assert(rr_compound_graph_interface_at(inside,1,&iface));
   assert(!strcmp(iface.id,"out.1") && iface.output && iface.signal_type==AUDIO);
   rr_compound_node_view_t view;
   assert(rr_compound_graph_node_at(flat,2,&view));
   assert(view.compound && !strcmp(view.instance_id,"rx") && view.x==30 && view.y==40);
   p=rr_compound_plan_build(cat,flat,error,sizeof(error));
   assert(p && rr_compound_plan_node_count(p)==4);
   assert(rr_compound_plan_wire_count(p)==3);
   assert(rr_compound_plan_island_count(p)==2);
   rr_compound_plan_free(p);
   rr_compound_graph_free(flat);

   /* A single existing DSP block is a valid IC by itself. Preserve the
    * upstream and downstream real wires across its INSIDE boundary. */
   rr_compound_graph_t *single=rr_compound_graph_new();
   assert(single);
   assert(rr_compound_graph_add_native(single,"src","test:source","rr-core"));
   assert(rr_compound_graph_add_native(single,"filter","test:filter","rr-core"));
   assert(rr_compound_graph_add_native(single,"sink","test:sink","rr-core"));
   assert(rr_compound_graph_add_port(single,"src","out",AUDIO,16000,true,false));
   assert(rr_compound_graph_add_port(single,"filter","in",AUDIO,16000,false,false));
   assert(rr_compound_graph_add_port(single,"filter","out",AUDIO,16000,true,false));
   assert(rr_compound_graph_add_port(single,"sink","in",AUDIO,16000,false,false));
   assert(rr_compound_graph_set_position(single,"filter",120,160));
   assert(rr_compound_graph_connect(single,cat,"src","out","filter","in"));
   assert(rr_compound_graph_connect(single,cat,"filter","out","sink","in"));
   const char *one_block[]={"filter"};
   assert(rr_compound_graph_collapse_selection(cat,&single,
      one_block,1,"user.rx.oneblock","filter.ic",1,error,sizeof(error)));
   assert(rr_compound_graph_node_count(single)==3);
   assert(rr_compound_graph_wire_count(single)==2);
   const rr_compound_graph_t *one_inside=
      rr_compound_catalog_graph(cat,"user.rx.oneblock");
   assert(one_inside && rr_compound_graph_node_count(one_inside)==1);
   assert(rr_compound_graph_interface_count(one_inside)==2);
   rr_compound_interface_view_t one_port={0};
   assert(rr_compound_graph_interface_at(one_inside,0,&one_port));
   assert(!strcmp(one_port.id,"in.1") && !one_port.output &&
      one_port.rate_hz==16000);
   assert(rr_compound_graph_interface_at(one_inside,1,&one_port));
   assert(!strcmp(one_port.id,"out.1") && one_port.output &&
      one_port.rate_hz==16000);
   rr_compound_plan_t *one_plan=rr_compound_plan_build(
      cat,single,error,sizeof(error));
   assert(one_plan && rr_compound_plan_node_count(one_plan)==3 &&
      rr_compound_plan_wire_count(one_plan)==2);
   assert(rr_compound_plan_port_count(one_plan)==4);
   bool found_filter_in=false,found_filter_out=false;
   for(size_t i=0;i<rr_compound_plan_port_count(one_plan);i++) {
      const rr_compound_plan_port_t *port=rr_compound_plan_port(one_plan,i);
      assert(port && port->rate_hz==16000 && port->signal_type==AUDIO);
      if(!strcmp(port->path,"filter.ic/filter") &&
         !strcmp(port->pin,"in") && !port->output)
         found_filter_in=true;
      if(!strcmp(port->path,"filter.ic/filter") &&
         !strcmp(port->pin,"out") && port->output)
         found_filter_out=true;
   }
   assert(found_filter_in && found_filter_out);
   rr_compound_plan_free(one_plan);
   rr_compound_graph_free(single);

   /* Prepared worker plans are owned snapshots: a server can retain one
    * while the catalog publishes a later graph generation. */
   rr_compound_plan_t *snapshot_root=rr_compound_plan_build(
      cat,rr_compound_catalog_graph(cat,"user.rx.wrap"),
      error,sizeof(error));
   assert(snapshot_root);
   rr_compound_plan_t *snapshot_copy=rr_compound_plan_clone(snapshot_root);
   assert(snapshot_copy && snapshot_copy!=snapshot_root);
   assert(rr_compound_plan_node_count(snapshot_root)==
          rr_compound_plan_node_count(snapshot_copy));
   assert(rr_compound_plan_wire_count(snapshot_root)==
          rr_compound_plan_wire_count(snapshot_copy));
   assert(rr_compound_plan_port_count(snapshot_copy)==
          rr_compound_plan_port_count(snapshot_root));
   const rr_compound_plan_port_t *clone_port=
      rr_compound_plan_port(snapshot_copy,0);
   assert(clone_port && clone_port->signal_type==IQ);
   rr_compound_plan_free(snapshot_root);
   assert(rr_compound_plan_node_count(snapshot_copy)>0);
   assert(rr_compound_plan_port(snapshot_copy,0)==clone_port);
   rr_compound_plan_free(snapshot_copy);
   assert(!rr_compound_plan_clone(NULL));

   /* AUTO single-clock processors inherit ONLY explicit connected
    * clocks; unconnected pins stay unresolved, no 48k default. */
   rr_compound_graph_t *auto_clock=rr_compound_graph_new();
   assert(auto_clock);
   assert(rr_compound_graph_add_native(auto_clock,"source",
      "test:source","rr-core"));
   assert(rr_compound_graph_add_native(auto_clock,"auto",
      "test:filter","rr-core"));
   assert(rr_compound_graph_add_native(auto_clock,"sink",
      "test:sink","rr-core"));
   assert(rr_compound_graph_add_native(auto_clock,"unwired",
      "test:filter","rr-core"));
   assert(rr_compound_graph_add_port(auto_clock,"source",
      "out",3,44100,true,false));
   assert(rr_compound_graph_add_port(auto_clock,"auto",
      "in",3,0,false,false));
   assert(rr_compound_graph_add_port(auto_clock,"auto",
      "out",3,0,true,false));
   assert(rr_compound_graph_add_port(auto_clock,"sink",
      "in",3,0,false,false));
   assert(rr_compound_graph_add_port(auto_clock,"unwired",
      "in",3,0,false,false));
   assert(rr_compound_graph_add_port(auto_clock,"unwired",
      "out",3,0,true,false));
   assert(rr_compound_graph_connect(auto_clock,cat,
      "source","out","auto","in"));
   assert(rr_compound_graph_connect(auto_clock,cat,
      "auto","out","sink","in"));
   rr_compound_plan_t *clockplan=rr_compound_plan_build(
      cat,auto_clock,error,sizeof(error));
   assert(clockplan);
   uint32_t resolved_rate=0;
   assert(rr_compound_plan_pcm_clock(clockplan,"auto",
      &resolved_rate)==RR_COMPOUND_CLOCK_RESOLVED);
   assert(resolved_rate==44100);
   resolved_rate=1234;
   assert(rr_compound_plan_pcm_clock(clockplan,"unwired",
      &resolved_rate)==RR_COMPOUND_CLOCK_UNKNOWN);
   assert(resolved_rate==0);
   assert(rr_compound_plan_pcm_clock(clockplan,"does.not.exist",
      &resolved_rate)==RR_COMPOUND_CLOCK_UNSUPPORTED);
   rr_compound_plan_free(clockplan);
   /* The opposite fixed-rate sink reveals a conflict through the AUTO
    * node; the compiler does not insert any resampler. */
   /* Replace the unconstrained sink with a separately fixed sink. */
   assert(rr_compound_graph_add_native(auto_clock,"fixed_sink",
      "test:sink","rr-core"));
   assert(rr_compound_graph_add_port(auto_clock,"fixed_sink",
      "in",3,48000,false,false));
   assert(rr_compound_graph_disconnect(auto_clock,
      "auto","out","sink","in"));
   assert(rr_compound_graph_connect(auto_clock,cat,
      "auto","out","fixed_sink","in"));
   clockplan=rr_compound_plan_build(cat,auto_clock,error,sizeof(error));
   assert(clockplan);
   assert(rr_compound_plan_pcm_clock(clockplan,"auto",
      &resolved_rate)==RR_COMPOUND_CLOCK_CONFLICT);
   assert(resolved_rate==0);
   /* The fixed-rate source remains independently 44.1 kHz. */
   assert(rr_compound_plan_pcm_clock(clockplan,"source",
      &resolved_rate)==RR_COMPOUND_CLOCK_RESOLVED);
   assert(resolved_rate==44100);
   /* A disconnected node must remain AUTO regardless of nearby wires. */
   assert(rr_compound_plan_pcm_clock(clockplan,"unwired",
      &resolved_rate)==RR_COMPOUND_CLOCK_UNKNOWN);
   assert(resolved_rate==0);
   rr_compound_plan_free(clockplan);
   rr_compound_graph_free(auto_clock);

   /* Independent clones share no mutable graph memory. */
   rr_compound_graph_t *independent=rr_compound_graph_clone(
      rr_compound_catalog_graph(cat,"user.rx.ssb"));
   assert(independent && rr_compound_graph_set_position(independent,"xlator",10,20));
   assert(rr_compound_catalog_publish(cat,"user.rx.ssb.copy",1,independent,error,sizeof(error)));
   assert(rr_compound_catalog_revision(cat,"user.rx.ssb")==1);

   /* Routing IC instances also preserve independent face labels in catalog. */
   rr_compound_graph_t *labelled=rr_compound_graph_new();
   assert(labelled && rr_compound_graph_add_instance(labelled,"a","user.rx.ssb"));
   assert(rr_compound_graph_add_instance(labelled,"b","user.rx.ssb"));
   assert(rr_compound_graph_set_instance_label(labelled,"a","First receiver"));
   assert(rr_compound_graph_set_instance_label(labelled,"b","Second receiver"));
   assert(rr_compound_catalog_publish(cat,"user.rx.placements",1,labelled,
                                      error,sizeof(error)));
   /* New definition revisions update every instance, preserving references. */
   rr_compound_graph_t *duplicate_revision=receiver(cat);
   assert(!rr_compound_catalog_publish(cat,"user.rx.ssb",1,duplicate_revision,error,sizeof(error)));
   rr_compound_graph_free(duplicate_revision);
   rr_compound_graph_t *v2=receiver(cat);
   assert(rr_compound_catalog_publish(cat,"user.rx.ssb",2,v2,error,sizeof(error)));
   assert(rr_compound_catalog_revision(cat,"user.rx.ssb")==2);
   /* A newer revision that drops a pin used by another definition must fail
    * without replacing the good revision or invalidating other instances. */
   rr_compound_graph_t *breaking=rr_compound_graph_new();
   assert(breaking && rr_compound_graph_add_native(breaking,"only","iq:only","iq-core"));
   assert(rr_compound_graph_add_port(breaking,"only","in",IQ,48000,false,false));
   assert(rr_compound_graph_expose(breaking,cat,"iq",false,"only","in"));
   assert(!rr_compound_catalog_publish(cat,"user.rx.ssb",3,breaking,error,sizeof(error)));
   assert(rr_compound_catalog_revision(cat,"user.rx.ssb")==2);
   rr_compound_graph_free(breaking);
   p=rr_compound_plan_build(cat,g,error,sizeof(error));
   assert(p && rr_compound_plan_wire_count(p)==3);
   rr_compound_plan_free(p);
   rr_compound_graph_free(g);
   /* A dedicated DSP definition remains privately compilable, but the
    * parent Graph has one opaque host with no private node paths or wires. */
   rr_compound_graph_t *dsp=rr_compound_graph_new();
   assert(dsp && rr_compound_graph_set_page_type(dsp,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(dsp,"in","gst:appsrc","gst"));
   assert(rr_compound_graph_add_native(dsp,"gain","gst:volume","gst"));
   assert(rr_compound_graph_add_native(dsp,"out","gst:appsink","gst"));
   assert(rr_compound_graph_add_port(dsp,"in","pcm",AUDIO,48000,true,false));
   assert(rr_compound_graph_add_port(dsp,"gain","in",AUDIO,48000,false,false));
   assert(rr_compound_graph_add_port(dsp,"gain","out",AUDIO,48000,true,false));
   assert(rr_compound_graph_add_port(dsp,"out","pcm",AUDIO,48000,false,false));
   assert(rr_compound_graph_connect(dsp,cat,"in","pcm","gain","in"));
   assert(rr_compound_graph_connect(dsp,cat,"gain","out","out","pcm"));
   assert(rr_compound_graph_expose(dsp,cat,"input",false,"gain","in"));
   assert(rr_compound_graph_expose(dsp,cat,"output",true,"gain","out"));
   assert(rr_compound_graph_expose_property(dsp,"volume","gain","volume"));
   assert(rr_compound_catalog_publish(cat,"user.dsp.gst",1,dsp,error,sizeof(error)));
   p=rr_compound_subprocess_plan_build(cat,"user.dsp.gst",error,sizeof(error));
   assert(p && rr_compound_plan_node_count(p)==3 &&
          rr_compound_plan_wire_count(p)==2);
   assert(rr_compound_plan_node(p,0)->page_type==RR_COMPOUND_PAGE_GSTREAMER);
   /* Launch syntax is deterministic and preserves each explicit pad wire.
    * The compiler is pure and need not have GStreamer installed. */
   char *launch=rr_gst_pipeline_generate(p,error,sizeof(error));
   assert(launch && strstr(launch,"appsrc name=rrn0") &&
          strstr(launch,"volume name=rrn1") &&
          strstr(launch,"appsink name=rrn2"));
   assert(strstr(launch,"rrn0.pcm ! rrn1.in") &&
          strstr(launch,"rrn1.out ! rrn2.pcm"));
   g_free(launch);
   rr_compound_plan_free(p);
   rr_compound_graph_t *outer=rr_compound_graph_new();
   assert(outer && rr_compound_graph_add_instance(outer,"worker","user.dsp.gst"));
   assert(rr_compound_graph_add_native(outer,"src","rr:src","rr-core"));
   assert(rr_compound_graph_add_native(outer,"sink","rr:sink","rr-core"));
   assert(rr_compound_graph_add_port(outer,"src","out",AUDIO,48000,true,false));
   assert(rr_compound_graph_add_port(outer,"sink","in",AUDIO,48000,false,false));
   assert(rr_compound_graph_connect(outer,cat,"src","out","worker","input"));
   assert(rr_compound_graph_connect(outer,cat,"worker","output","sink","in"));
   p=rr_compound_plan_build(cat,outer,error,sizeof(error));
   assert(p && rr_compound_plan_node_count(p)==3 &&
          rr_compound_plan_wire_count(p)==2);
   const rr_compound_plan_node_t *host=find(p,"worker");
   assert(host && !strcmp(host->provider,"gst-host") &&
          !strcmp(host->plugin_id,"user.dsp.gst") &&
          host->page_type==RR_COMPOUND_PAGE_GSTREAMER &&
          host->definition_revision==1);
   assert(!rr_compound_subprocess_plan_build(cat,"user.rx.wrap",
                                            error,sizeof(error)));
   assert(!find(p,"worker/gain") && !find(p,"worker/in"));
   const rr_compound_plan_wire_t *entry=rr_compound_plan_wire(p,0);
   assert(entry && !strcmp(entry->target,"worker") &&
          !strcmp(entry->input,"input"));
   assert(rr_compound_resolve_property(cat,outer,"worker","volume",
                                       path,sizeof(path),property,sizeof(property)));
   assert(!strcmp(path,"worker/gain") && !strcmp(property,"volume"));
   rr_compound_plan_free(p);
   rr_compound_graph_free(outer);
   /* The IC's public pins can bind directly to explicitly enumerated
    * request pads. A tee needs distinct concrete src_N ports for branches;
    * generated pipelines must not invent fan-out or hidden queues. */
   rr_compound_graph_t *branch=rr_compound_graph_new();
   assert(branch && rr_compound_graph_set_page_type(branch,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(branch,"split","gst:tee","gst"));
   assert(rr_compound_graph_add_native(branch,"left","gst:queue","gst"));
   assert(rr_compound_graph_add_native(branch,"right","gst:queue","gst"));
   assert(rr_compound_graph_add_port(branch,"split","sink",AUDIO,48000,false,false));
   assert(rr_compound_graph_add_port(branch,"split","src_0",AUDIO,48000,true,false));
   assert(rr_compound_graph_add_port(branch,"split","src_1",AUDIO,48000,true,false));
   assert(rr_compound_graph_add_port(branch,"left","sink",AUDIO,48000,false,false));
   assert(rr_compound_graph_add_port(branch,"left","src",AUDIO,48000,true,false));
   assert(rr_compound_graph_add_port(branch,"right","sink",AUDIO,48000,false,false));
   assert(rr_compound_graph_add_port(branch,"right","src",AUDIO,48000,true,false));
   assert(rr_compound_graph_connect(branch,cat,"split","src_0","left","sink"));
   assert(rr_compound_graph_connect(branch,cat,"split","src_1","right","sink"));
   assert(rr_compound_graph_expose(branch,cat,"IN",false,"split","sink"));
   assert(rr_compound_graph_expose(branch,cat,"LEFT",true,"left","src"));
   assert(rr_compound_graph_expose(branch,cat,"RIGHT",true,"right","src"));
   assert(rr_compound_graph_interface_count(branch)==3);
   assert(rr_compound_catalog_publish(cat,"user.gst.tee",1,branch,error,sizeof(error)));
   p=rr_compound_subprocess_plan_build(cat,"user.gst.tee",error,sizeof(error));
   assert(p && rr_compound_plan_wire_count(p)==2);
   launch=rr_gst_pipeline_generate(p,error,sizeof(error));
   assert(launch && strstr(launch,"tee name=rrn0") &&
          strstr(launch,"rrn0.src_0 ! rrn1.sink") &&
          strstr(launch,"rrn0.src_1 ! rrn2.sink"));
   g_free(launch);
   rr_compound_plan_free(p);
   /* A Gst output pad is single-consumer. The typed graph permits
    * ordinary PCM fanout, but the Gst launcher must require an explicit
    * tee with separately numbered request pads. */
   rr_compound_graph_t *fanout=rr_compound_graph_new();
   assert(fanout && rr_compound_graph_set_page_type(fanout,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(fanout,"source","gst:appsrc","gst"));
   assert(rr_compound_graph_add_native(fanout,"one","gst:queue","gst"));
   assert(rr_compound_graph_add_native(fanout,"two","gst:queue","gst"));
   assert(rr_compound_graph_add_port(fanout,"source","src",AUDIO,48000,true,false));
   assert(rr_compound_graph_add_port(fanout,"one","sink",AUDIO,48000,false,false));
   assert(rr_compound_graph_add_port(fanout,"two","sink",AUDIO,48000,false,false));
   assert(rr_compound_graph_connect(fanout,cat,"source","src","one","sink"));
   assert(rr_compound_graph_connect(fanout,cat,"source","src","two","sink"));
   p=rr_compound_plan_build(cat,fanout,error,sizeof(error));
   assert(p && !rr_gst_pipeline_generate(p,error,sizeof(error)));
   assert(strstr(error,"pad is wired more than once"));
   rr_compound_plan_free(p);
   rr_compound_graph_free(fanout);
   /* Graph names can contain punctuation not legal in Gst pad identifiers:
    * reject those at compilation rather than emitting an unsafe launcher. */
   rr_compound_graph_t *badpad=rr_compound_graph_new();
   assert(badpad && rr_compound_graph_set_page_type(badpad,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(badpad,"src","gst:appsrc","gst"));
   assert(rr_compound_graph_add_native(badpad,"sink","gst:appsink","gst"));
   assert(rr_compound_graph_add_port(badpad,"src","src-bad",AUDIO,48000,true,false));
   assert(rr_compound_graph_add_port(badpad,"sink","sink",AUDIO,48000,false,false));
   assert(rr_compound_graph_connect(badpad,cat,"src","src-bad","sink","sink"));
   p=rr_compound_plan_build(cat,badpad,error,sizeof(error));
   assert(p && !rr_gst_pipeline_generate(p,error,sizeof(error)));
   assert(strstr(error,"non-concrete pad identifier"));
   rr_compound_plan_free(p);
   rr_compound_graph_free(badpad);
   /* One GStreamer execution island may include LV2-wrapped elements, using
    * the factory name resolved by the fwdsp plugin registry. */
   rr_compound_graph_t *mixed=rr_compound_graph_new();
   assert(mixed && rr_compound_graph_set_page_type(mixed,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(mixed,"source","gst:appsrc","gst"));
   assert(rr_compound_graph_add_native(mixed,"effect","lv2:calf-sourceforge-net-plugins-compressor","lv2"));
   assert(rr_compound_graph_add_native(mixed,"sink","gst:appsink","gst"));
   assert(!rr_compound_graph_add_native(mixed,"foreign","gr:filter","gr"));
   assert(rr_compound_graph_add_port(mixed,"source","src",AUDIO,48000,true,false));
   assert(rr_compound_graph_add_port(mixed,"effect","sink",AUDIO,48000,false,false));
   assert(rr_compound_graph_add_port(mixed,"effect","src",AUDIO,48000,true,false));
   assert(rr_compound_graph_add_port(mixed,"sink","sink",AUDIO,48000,false,false));
   assert(rr_compound_graph_connect(mixed,cat,"source","src","effect","sink"));
   assert(rr_compound_graph_connect(mixed,cat,"effect","src","sink","sink"));
   assert(rr_compound_graph_expose_property(mixed,"COMPRESS","effect","threshold"));
   assert(rr_compound_graph_expose(mixed,cat,"IN",false,"effect","sink"));
   assert(rr_compound_graph_expose(mixed,cat,"OUT",true,"effect","src"));
   assert(rr_compound_catalog_publish(cat,"user.gst.lv2mix",1,mixed,error,sizeof(error)));
   p=rr_compound_subprocess_plan_build(cat,"user.gst.lv2mix",error,sizeof(error));
   assert(p && rr_compound_plan_node_count(p)==3 &&
          rr_compound_plan_wire_count(p)==2);
   launch=rr_gst_pipeline_generate(p,error,sizeof(error));
   assert(launch && strstr(launch,"appsrc name=rrn0") &&
          strstr(launch,"calf-sourceforge-net-plugins-compressor name=rrn1") &&
          strstr(launch,"appsink name=rrn2") &&
          strstr(launch,"rrn0.src ! rrn1.sink") &&
          strstr(launch,"rrn1.src ! rrn2.sink"));
   char element_name[32]={0};
   assert(rr_gst_pipeline_element_name(p,"effect",element_name,sizeof(element_name)));
   assert(!strcmp(element_name,"rrn1"));
   assert(rr_gst_pipeline_element_name(p,"source",element_name,sizeof(element_name)));
   assert(!strcmp(element_name,"rrn0"));
   assert(!rr_gst_pipeline_element_name(p,"unknown",element_name,sizeof(element_name)));
   assert(!rr_gst_pipeline_element_name(p,"effect",element_name,3));
   assert(!rr_gst_pipeline_element_name(NULL,"effect",element_name,sizeof(element_name)));
   g_free(launch);
   rr_compound_plan_free(p);
   /* Raw LV2 URIs are not Gst element factories. */
   rr_compound_graph_t *uri=rr_compound_graph_new();
   assert(uri && rr_compound_graph_set_page_type(uri,RR_COMPOUND_PAGE_LV2));
   assert(rr_compound_graph_add_native(uri,"effect","urn:example:effect","lv2"));
   assert(rr_compound_catalog_publish(cat,"user.lv2.uri",1,uri,error,sizeof(error)));
   p=rr_compound_subprocess_plan_build(cat,"user.lv2.uri",error,sizeof(error));
   assert(p);
   assert(!rr_gst_pipeline_generate(p,error,sizeof(error)));
   char unsupported_name[16]={0};
   assert(!rr_gst_pipeline_element_name(p,"effect",
      unsupported_name,sizeof(unsupported_name)));
   rr_compound_plan_free(p);
   /* The exact same public IC interface is permitted for both alternative
    * providers, but never leaks native children into a Routing page. */
   for(unsigned domain_type=RR_COMPOUND_PAGE_GNURADIO;
       domain_type<=RR_COMPOUND_PAGE_LV2;domain_type++) {
      rr_compound_graph_t *typed=rr_compound_graph_new();
      assert(typed && rr_compound_graph_set_page_type(typed,
         (rr_compound_page_type_t)domain_type));
      const char *provider=domain_type==RR_COMPOUND_PAGE_GNURADIO?"gr":"lv2";
      const char *plugin=domain_type==RR_COMPOUND_PAGE_GNURADIO?
         "gr:blocks_multiply_const_vxx":"lv2:gain";
      assert(rr_compound_graph_add_native(typed,"processor",plugin,provider));
      /* A specialized IC must publish instance-private plugin controls,
       * not just PCM endpoints. Reject accidental foreign targets. */
      assert(rr_compound_graph_expose_property(typed,
         "GAIN","processor","gain"));
      rr_compound_property_view_t alias={0};
      assert(rr_compound_graph_property_count(typed)==1);
      assert(rr_compound_graph_property_at(typed,0,&alias));
      assert(!strcmp(alias.external_id,"GAIN"));
      assert(!strcmp(alias.node_id,"processor"));
      assert(!strcmp(alias.property_id,"gain"));
      assert(!rr_compound_graph_property_at(typed,1,&alias));
      assert(!rr_compound_graph_property_at(typed,0,NULL));
      assert(!rr_compound_graph_expose_property(typed,
         "GAIN","processor","other"));
      assert(!rr_compound_graph_expose_property(typed,
         "MISSING","absent","gain"));
      assert(rr_compound_graph_add_port(typed,"processor","in",AUDIO,48000,false,false));
      assert(rr_compound_graph_add_port(typed,"processor","out",AUDIO,48000,true,false));
      assert(rr_compound_graph_expose(typed,cat,"IN",false,"processor","in"));
      assert(rr_compound_graph_expose(typed,cat,"OUT",true,"processor","out"));
      const char *definition=domain_type==RR_COMPOUND_PAGE_GNURADIO?
         "user.gr.test":"user.lv2.test";
      assert(rr_compound_catalog_publish(cat,definition,1,typed,error,sizeof(error)));
      rr_compound_graph_t *shell=rr_compound_graph_new();
      assert(shell && rr_compound_graph_add_instance(shell,"ic",definition));
      assert(rr_compound_graph_add_instance(shell,"ic2",definition));
      char path1[RR_COMPOUND_PATH_MAX],path2[RR_COMPOUND_PATH_MAX];
      char prop1[RR_COMPOUND_NAME_MAX],prop2[RR_COMPOUND_NAME_MAX];
      assert(rr_compound_resolve_property(cat,shell,"ic","GAIN",
         path1,sizeof(path1),prop1,sizeof(prop1)));
      assert(rr_compound_resolve_property(cat,shell,"ic2","GAIN",
         path2,sizeof(path2),prop2,sizeof(prop2)));
      assert(!strcmp(path1,"ic/processor") &&
             !strcmp(path2,"ic2/processor") &&
             !strcmp(prop1,"gain") && !strcmp(prop2,"gain"));
      assert(!rr_compound_resolve_property(cat,shell,"ic","SECRET",
         path1,sizeof(path1),prop1,sizeof(prop1)));
      p=rr_compound_plan_build(cat,shell,error,sizeof(error));
      assert(p && rr_compound_plan_node_count(p)==2);
      assert(rr_compound_plan_node(p,0)->page_type==
         (rr_compound_page_type_t)domain_type);
      rr_compound_plan_free(p);
      rr_compound_graph_free(shell);
   }
   /* A malformed private worker plan must be rejected even though the
    * parent sees only the opaque host. In particular a stale binding
    * cannot accidentally turn into a new parent-visible endpoint. */
   rr_compound_graph_t *invalid_worker=rr_compound_graph_new();
   assert(invalid_worker &&
          rr_compound_graph_set_page_type(invalid_worker,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(invalid_worker,"first","gst:volume","gst"));
   assert(rr_compound_graph_add_port(invalid_worker,"first","out",AUDIO,48000,true,false));
   assert(rr_compound_graph_expose(invalid_worker,cat,"output",true,"first","out"));
   /* Valid but differently typed factory instances are permitted only
    * inside their own domain, not as another provider in the same worker. */
   assert(!rr_compound_graph_add_native(invalid_worker,"foreign","gr:gain","gr"));
   assert(rr_compound_catalog_publish(cat,"user.dsp.valid",1,
                                      invalid_worker,error,sizeof(error)));
   rr_compound_graph_t *invalid_revision=rr_compound_graph_clone(
      rr_compound_catalog_graph(cat,"user.dsp.valid"));
   assert(invalid_revision);
   assert(rr_compound_graph_page_type(invalid_revision)==RR_COMPOUND_PAGE_GSTREAMER);
   assert(!rr_compound_graph_set_page_type(invalid_revision,RR_COMPOUND_PAGE_GRAPH));
   rr_compound_graph_free(invalid_revision);
   /* Entire catalog survives a versioned text roundtrip, with nested
    * interfaces, positions, stable IDs and property forwarding intact. */
   char *serialized=rr_compound_catalog_format(cat);
   assert(serialized && strstr(serialized,"[compound-catalog]"));
   rr_compound_catalog_t *restored=rr_compound_catalog_parse(serialized,error,sizeof(error));
   assert(restored);
   const rr_compound_graph_t *saved_gst=rr_compound_catalog_graph(restored,
      "user.fx.gain");
   assert(saved_gst && rr_compound_graph_import_source(saved_gst) &&
      !strcmp(rr_compound_graph_import_source(saved_gst),
              "appsrc name=rx-src ! volume ! appsink name=hub-sink"));
   /* Exposed control aliases survive serialization on specialized ICs;
    * their native targets remain private to each placed worker instance. */
   for(unsigned kind=RR_COMPOUND_PAGE_GNURADIO;kind<=RR_COMPOUND_PAGE_LV2;kind++) {
      const char *id=kind==RR_COMPOUND_PAGE_GNURADIO?
         "user.gr.test":"user.lv2.test";
      const rr_compound_graph_t *definition=rr_compound_catalog_graph(restored,id);
      rr_compound_property_view_t alias={0};
      assert(definition && rr_compound_graph_property_count(definition)==1);
      assert(rr_compound_graph_property_at(definition,0,&alias));
      assert(!strcmp(alias.external_id,"GAIN") &&
             !strcmp(alias.node_id,"processor") &&
             !strcmp(alias.property_id,"gain"));
      rr_compound_graph_t *outside=rr_compound_graph_new();
      assert(outside && rr_compound_graph_add_instance(outside,"one",id));
      assert(rr_compound_graph_add_instance(outside,"two",id));
      char native1[RR_COMPOUND_PATH_MAX],native2[RR_COMPOUND_PATH_MAX];
      char control1[RR_COMPOUND_NAME_MAX],control2[RR_COMPOUND_NAME_MAX];
      assert(rr_compound_resolve_property(restored,outside,"one","GAIN",
         native1,sizeof(native1),control1,sizeof(control1)));
      assert(rr_compound_resolve_property(restored,outside,"two","GAIN",
         native2,sizeof(native2),control2,sizeof(control2)));
      assert(!strcmp(native1,"one/processor") &&
             !strcmp(native2,"two/processor") &&
             !strcmp(control1,"gain") && !strcmp(control2,"gain"));
      rr_compound_graph_free(outside);
   }
   const rr_compound_graph_t *faces=rr_compound_catalog_graph(restored,
      "user.rx.placements");
   rr_compound_node_view_t a_face={0},b_face={0};
   assert(faces && rr_compound_graph_node_at(faces,0,&a_face) &&
          rr_compound_graph_node_at(faces,1,&b_face));
   assert(!strcmp(a_face.label,"First receiver") &&
          !strcmp(b_face.label,"Second receiver"));
   if (!restored) fprintf(stderr,"catalog parse failed: %s\n",error);
   assert(restored);
   assert(rr_compound_catalog_definition_count(restored)==rr_compound_catalog_definition_count(cat));
   assert(rr_compound_catalog_revision(restored,"user.rx.ssb")==2);
   const rr_compound_graph_t *restored_child=
      rr_compound_catalog_graph(restored,"user.rx.collapsed");
   assert(restored_child && rr_compound_graph_wire_count(restored_child)==1);
   assert(rr_compound_graph_interface_count(restored_child)==2);
   assert(!rr_compound_catalog_parse("not a compound catalog",error,sizeof(error)));
   /* Opt-in catalog teardown removes placements and their cables, while
    * preserving the source catalog and unrelated reusable definitions. */
   rr_compound_catalog_t *teardown=rr_compound_catalog_new();
   rr_compound_graph_t *teardown_child=rr_compound_graph_new();
   rr_compound_graph_t *teardown_parent=rr_compound_graph_new();
   assert(teardown && teardown_child && teardown_parent);
   assert(rr_compound_catalog_publish(teardown,"page.42",1,
      teardown_child,error,sizeof(error)));
   assert(rr_compound_graph_add_instance(teardown_parent,"first","page.42"));
   assert(rr_compound_graph_add_instance(teardown_parent,"second","page.42"));
   assert(rr_compound_catalog_publish(teardown,"page.1",1,
      teardown_parent,error,sizeof(error)));
   size_t removed_count=0,removed_wires=0;
   char *after_unwrap=rr_compound_catalog_unplace_and_remove(
      teardown,"page.42",&removed_count,&removed_wires,error,sizeof(error));
   assert(after_unwrap && removed_count==2 && removed_wires==0);
   rr_compound_catalog_t *after_catalog=rr_compound_catalog_parse(
      after_unwrap,error,sizeof(error));
   assert(after_catalog && !rr_compound_catalog_graph(after_catalog,"page.42"));
   assert(rr_compound_graph_node_count(rr_compound_catalog_graph(
      after_catalog,"page.1"))==0);
   assert(rr_compound_graph_node_count(rr_compound_catalog_graph(
      teardown,"page.1"))==2);
   rr_compound_catalog_free(after_catalog);
   rr_compound_catalog_text_free(after_unwrap);
   rr_compound_catalog_free(teardown);
   rr_compound_catalog_t *preserve_catalog=rr_compound_catalog_new();
   rr_compound_graph_t *preserve_graph=rr_compound_graph_new();
   assert(preserve_catalog && preserve_graph);
   assert(rr_compound_graph_add_native(preserve_graph,
      "decoder","rr:decoder","rr-core"));
   assert(rr_compound_catalog_publish(preserve_catalog,"page.77",1,
      preserve_graph,error,sizeof(error)));
   assert(rr_compound_catalog_definition_has_contents(
      preserve_catalog,"page.77"));
   char *refused=rr_compound_catalog_unplace_and_remove(
      preserve_catalog,"page.77",NULL,NULL,error,sizeof(error));
   assert(!refused && strstr(error,"migrate"));
   assert(rr_compound_catalog_graph(preserve_catalog,"page.77"));
   rr_compound_catalog_free(preserve_catalog);
   /* One shared inside-connector edit for every host: removing a public
    * pin used by an outside instance must fail without altering the input. */
   rr_compound_catalog_t *pins=rr_compound_catalog_new();
   rr_compound_graph_t *pins_child=rr_compound_graph_new();
   assert(pins && pins_child);
   assert(rr_compound_graph_add_native(pins_child,
      "tap","rr:tap","rr-core"));
   assert(rr_compound_graph_add_port(pins_child,"tap","out",
      AUDIO,16000,true,false));
   assert(rr_compound_graph_expose(pins_child,pins,
      "OUT",true,"tap","out"));
   assert(rr_compound_catalog_publish(pins,"page.83",1,
      pins_child,error,sizeof(error)));
   char *pins_before=rr_compound_catalog_format(pins);
   assert(pins_before);
   char *pins_after=rr_compound_catalog_unexpose_binding(
      pins_before,"page.83","OUT",true,"tap","out",error,sizeof(error));
   assert(pins_after && strcmp(pins_before,pins_after));
   rr_compound_catalog_t *pins_parsed=rr_compound_catalog_parse(
      pins_after,error,sizeof(error));
   assert(pins_parsed && rr_compound_catalog_revision(pins_parsed,
      "page.83")==2);
   assert(rr_compound_graph_interface_count(
      rr_compound_catalog_graph(pins_parsed,"page.83"))==0);
   assert(!rr_compound_catalog_unexpose_binding(
      pins_before,"page.83","NO_SUCH_PIN",true,"tap","out",
      error,sizeof(error)));
   assert(rr_compound_catalog_revision(pins,"page.83")==1);
   rr_compound_catalog_free(pins_parsed);
   rr_compound_catalog_text_free(pins_after);
   rr_compound_catalog_text_free(pins_before);
   rr_compound_catalog_free(pins);
   /* A label belongs to a single outside instance, never its definition. */
   rr_compound_catalog_t *labels=rr_compound_catalog_new();
   rr_compound_graph_t *labels_child=rr_compound_graph_new();
   rr_compound_graph_t *labels_parent=rr_compound_graph_new();
   assert(labels && labels_child && labels_parent);
   assert(rr_compound_catalog_publish(labels,"page.55",1,
      labels_child,error,sizeof(error)));
   assert(rr_compound_graph_add_instance(labels_parent,"one","page.55"));
   assert(rr_compound_graph_add_instance(labels_parent,"two","page.55"));
   assert(rr_compound_catalog_publish(labels,"page.1",1,
      labels_parent,error,sizeof(error)));
   char *labels_before=rr_compound_catalog_format(labels);
   char *labels_after=rr_compound_catalog_set_placement_label(
      labels_before,"page.1","one","My receiver",error,sizeof(error));
   assert(labels_after);
   rr_compound_catalog_t *labels_read=rr_compound_catalog_parse(
      labels_after,error,sizeof(error));
   rr_compound_node_view_t la={0},lb={0};
   const rr_compound_graph_t *labels_root=rr_compound_catalog_graph(labels_read,"page.1");
   assert(labels_root && rr_compound_graph_node_at(labels_root,0,&la));
   assert(rr_compound_graph_node_at(labels_root,1,&lb));
   assert(!strcmp(la.label,"My receiver") && !lb.label[0]);
   assert(rr_compound_catalog_revision(labels_read,"page.1")==2);
   assert(rr_compound_catalog_revision(labels,"page.1")==1);
   rr_compound_catalog_free(labels_read);
   rr_compound_catalog_text_free(labels_after);
   rr_compound_catalog_text_free(labels_before);
   rr_compound_catalog_free(labels);

   /* Changing an inside pin is rejected while any public instance wire
    * uses that pin. No partial publication or source mutation. */
   rr_compound_catalog_t *wired=rr_compound_catalog_new();
   rr_compound_graph_t *wired_child=rr_compound_graph_new();
   rr_compound_graph_t *wired_owner=rr_compound_graph_new();
   assert(wired && wired_child && wired_owner);
   assert(rr_compound_graph_add_native(wired_child,"sink",
      "rr:sink","rr-core"));
   assert(rr_compound_graph_add_port(wired_child,"sink","in",
      AUDIO,16000,false,false));
   assert(rr_compound_graph_expose(wired_child,wired,
      "PCM_IN",false,"sink","in"));
   assert(rr_compound_catalog_publish(wired,"page.90",1,
      wired_child,error,sizeof(error)));
   assert(rr_compound_graph_add_native(wired_owner,"src",
      "rr:source","rr-core"));
   assert(rr_compound_graph_add_port(wired_owner,"src","out",
      AUDIO,16000,true,false));
   assert(rr_compound_graph_add_instance(wired_owner,"instance","page.90"));
   assert(rr_compound_graph_connect(wired_owner,wired,
      "src","out","instance","PCM_IN"));
   assert(rr_compound_catalog_publish(wired,"page.1",1,
      wired_owner,error,sizeof(error)));
   char *wired_before=rr_compound_catalog_format(wired);
   assert(wired_before);
   char *should_fail=rr_compound_catalog_unexpose_binding(wired_before,
      "page.90","PCM_IN",false,"sink","in",error,sizeof(error));
   assert(!should_fail);
   assert(rr_compound_catalog_revision(wired,"page.90")==1);
   assert(rr_compound_graph_wire_count(rr_compound_catalog_graph(
      wired,"page.1"))==1);
   /* The saved catalog must preserve the outside placement identity,
    * public pin and external cable, not merely the definition itself. */
   rr_compound_catalog_t *wired_reload=rr_compound_catalog_parse(
      wired_before,error,sizeof(error));
   assert(wired_reload);
   const rr_compound_graph_t *reloaded_child=
      rr_compound_catalog_graph(wired_reload,"page.90");
   const rr_compound_graph_t *reloaded_owner=
      rr_compound_catalog_graph(wired_reload,"page.1");
   rr_compound_interface_view_t saved_pin={0};
   rr_compound_node_view_t saved_instance={0};
   rr_compound_wire_view_t saved_wire={0};
   assert(reloaded_child && reloaded_owner);
   assert(rr_compound_graph_interface_count(reloaded_child)==1);
   assert(rr_compound_graph_interface_at(reloaded_child,0,&saved_pin));
   assert(!strcmp(saved_pin.id,"PCM_IN") && !saved_pin.output);
   assert(rr_compound_graph_node_at(reloaded_owner,1,&saved_instance));
   assert(saved_instance.compound && !strcmp(saved_instance.instance_id,"instance"));
   assert(!strcmp(saved_instance.definition_id,"page.90"));
   assert(rr_compound_graph_wire_count(reloaded_owner)==1);
   assert(rr_compound_graph_wire_at(reloaded_owner,0,&saved_wire));
   assert(!strcmp(saved_wire.target,"instance") &&
          !strcmp(saved_wire.input,"PCM_IN") &&
          !strcmp(saved_wire.source,"src") &&
          !strcmp(saved_wire.output,"out"));
   rr_compound_catalog_free(wired_reload);
   rr_compound_catalog_text_free(wired_before);
   rr_compound_catalog_free(wired);



   /* A shared public input with AUTO then fixed-rate bindings must
    * advertise its actual constrained rate, regardless of insertion order. */
   rr_compound_graph_t *shared_rate=rr_compound_graph_new();
   assert(shared_rate);
   assert(rr_compound_graph_add_native(shared_rate,"auto_sink","rr:auto","rr-core"));
   assert(rr_compound_graph_add_native(shared_rate,"fixed_sink","rr:fixed","rr-core"));
   assert(rr_compound_graph_add_port(shared_rate,"auto_sink","in",AUDIO,0,false,true));
   assert(rr_compound_graph_add_port(shared_rate,"fixed_sink","in",AUDIO,16000,false,false));
   assert(rr_compound_graph_expose(shared_rate,cat,"IN",false,"auto_sink","in"));
   assert(rr_compound_graph_expose(shared_rate,cat,"IN",false,"fixed_sink","in"));
   rr_compound_interface_view_t shared_iface={0};
   assert(rr_compound_graph_interface_count(shared_rate)==1);
   assert(rr_compound_graph_interface_at(shared_rate,0,&shared_iface));
   assert(shared_iface.rate_hz==16000 && !shared_iface.allow_mix);
   assert(rr_compound_catalog_publish(cat,"user.shared.rate",1,
      shared_rate,error,sizeof(error)));
   rr_compound_graph_t *shared_outer=rr_compound_graph_new();
   assert(shared_outer && rr_compound_graph_add_instance(shared_outer,
      "shared","user.shared.rate"));
   assert(rr_compound_graph_add_native(shared_outer,"wrong","rr:wrong","rr-core"));
   assert(rr_compound_graph_add_port(shared_outer,"wrong","out",AUDIO,48000,true,false));
   assert(!rr_compound_graph_connect(shared_outer,cat,
      "wrong","out","shared","IN"));
   rr_compound_graph_free(shared_outer);

   /* Two fixed clocks cannot be silently combined at one AUTO mix input,
    * even though each source is independently compatible with its pin. */
   rr_compound_graph_t *mixed_clocks=rr_compound_graph_new();
   assert(mixed_clocks);
   assert(rr_compound_graph_add_native(mixed_clocks,"src16","rr:src","rr-core"));
   assert(rr_compound_graph_add_native(mixed_clocks,"src48","rr:src","rr-core"));
   assert(rr_compound_graph_add_native(mixed_clocks,"mix","rr:mix","rr-core"));
   assert(rr_compound_graph_add_port(mixed_clocks,"src16","out",AUDIO,16000,true,false));
   assert(rr_compound_graph_add_port(mixed_clocks,"src48","out",AUDIO,48000,true,false));
   assert(rr_compound_graph_add_port(mixed_clocks,"mix","in",AUDIO,0,false,true));
   assert(rr_compound_graph_connect(mixed_clocks,cat,"src16","out","mix","in"));
   assert(rr_compound_graph_connect(mixed_clocks,cat,"src48","out","mix","in"));
   rr_compound_plan_t *bad_mix=rr_compound_plan_build(cat,
      mixed_clocks,error,sizeof(error));
   assert(!bad_mix && strstr(error,"producer clocks"));
   assert(rr_compound_graph_disconnect(mixed_clocks,"src48","out","mix","in"));
   rr_compound_plan_t *good_mix=rr_compound_plan_build(cat,
      mixed_clocks,error,sizeof(error));
   assert(good_mix);
   rr_compound_plan_free(good_mix);
   rr_compound_graph_free(mixed_clocks);

   /* Public setters reject a missing instance instead of dereferencing it. */
   rr_compound_graph_t *invalid_setter=rr_compound_graph_new();
   assert(invalid_setter);
   assert(!rr_compound_graph_set_position(invalid_setter,NULL,1,2));
   assert(!rr_compound_graph_retarget_instance(invalid_setter,NULL,"user.shared.rate"));
   rr_compound_graph_free(invalid_setter);

   /* IC INSIDE/OUTSIDE message sockets share precisely the same typed
    * binding contract as PCM. No hidden RPC dispatch or PTT path. */
   rr_compound_catalog_t *msgcat=rr_compound_catalog_new();
   rr_compound_graph_t *msginside=rr_compound_graph_new();
   rr_compound_graph_t *msgoutside=rr_compound_graph_new();
   assert(msgcat && msginside && msgoutside);
   assert(rr_compound_graph_add_native(msginside,
      "handler","rr:rpc.service","rr-core"));
   assert(rr_compound_graph_add_port(msginside,"handler","request",
      0x1001u,0,false,false));
   assert(rr_compound_graph_add_port(msginside,"handler","reply",
      0x1001u,0,true,false));
   assert(rr_compound_graph_expose(msginside,msgcat,
      "REQUEST",false,"handler","request"));
   assert(rr_compound_graph_expose(msginside,msgcat,
      "REPLY",true,"handler","reply"));
   assert(rr_compound_catalog_publish(msgcat,"user.rpc.service",1,
      msginside,error,sizeof(error)));
   assert(rr_compound_graph_add_native(msgoutside,
      "client","rr:rpc.client","rr-core"));
   assert(rr_compound_graph_add_port(msgoutside,"client","request",
      0x1001u,0,true,false));
   assert(rr_compound_graph_add_port(msgoutside,"client","reply",
      0x1001u,0,false,false));
   assert(rr_compound_graph_add_instance(msgoutside,"service",
      "user.rpc.service"));
   assert(rr_compound_graph_set_instance_label(msgoutside,"service",
      "Repeater Controller"));
   assert(rr_compound_graph_connect(msgoutside,msgcat,
      "client","request","service","REQUEST"));
   assert(rr_compound_graph_connect(msgoutside,msgcat,
      "service","REPLY","client","reply"));
   assert(rr_compound_catalog_publish(msgcat,"page.1",1,
      msgoutside,error,sizeof(error)));
   rr_compound_plan_t *msgplan=rr_compound_plan_build(msgcat,
      rr_compound_catalog_graph(msgcat,"page.1"),error,sizeof(error));
   assert(msgplan && rr_compound_plan_wire_count(msgplan)==2);
   for(size_t i=0;i<rr_compound_plan_wire_count(msgplan);i++) {
      const rr_compound_plan_wire_t *wire=rr_compound_plan_wire(msgplan,i);
      assert(wire && wire->signal_type==0x1001u && wire->rate_hz==0);
   }
   rr_compound_plan_free(msgplan);
   rr_compound_catalog_free(msgcat);

   /* Public bindings are an API contract. Even an explicit destructive
    * conversion must refuse to strand an exported inside pin. */
   rr_compound_catalog_t *blocked_catalog=rr_compound_catalog_new();
   rr_compound_graph_t *blocked_child=rr_compound_graph_new();
   rr_compound_graph_t *blocked_owner=rr_compound_graph_new();
   assert(blocked_catalog && blocked_child && blocked_owner);
   assert(rr_compound_catalog_publish(blocked_catalog,"page.51",1,
      blocked_child,error,sizeof(error)));
   assert(rr_compound_graph_add_instance(blocked_owner,"placed","page.51"));
   assert(rr_compound_graph_expose(blocked_owner,blocked_catalog,
      "PUBLIC",false,"placed","MISSING")==false);
   assert(rr_compound_graph_add_native(blocked_owner,"device","test:source","rr-core"));
   assert(rr_compound_graph_add_port(blocked_owner,"device","out",
      AUDIO,16000,true,false));
   assert(rr_compound_graph_expose(blocked_owner,blocked_catalog,
      "PUBLIC",true,"device","out"));
   assert(!rr_compound_graph_remove_instance(blocked_owner,"device"));
   rr_compound_graph_free(blocked_owner);
   rr_compound_catalog_free(blocked_catalog);

   /* Typed native LV2 auxiliary inputs: a NUMBER/CV source is not a
    * MIDI byte source. The IC must expose each pin explicitly, and only
    * the exact matching parent cable can authorize delivery. */
   rr_compound_catalog_t *auxcat=rr_compound_catalog_new();
   rr_compound_graph_t *auxdef=rr_compound_graph_new();
   rr_compound_graph_t *auxroot=rr_compound_graph_new();
   assert(auxcat && auxdef && auxroot);
   assert(rr_compound_graph_set_page_type(auxdef,RR_COMPOUND_PAGE_LV2));
   assert(rr_compound_graph_add_native(auxdef,"filter",
      "lv2:urn:example:filter","lv2"));
   assert(rr_compound_graph_add_port(auxdef,"filter","sink",3,48000,false,false));
   assert(rr_compound_graph_add_port(auxdef,"filter","src",3,48000,true,false));
   assert(rr_compound_graph_add_port(auxdef,"filter","cv:cutoff",2,0,false,false));
   assert(rr_compound_graph_add_port(auxdef,"filter","midi:input",9,0,false,false));
   assert(rr_compound_graph_expose(auxdef,auxcat,"IN",false,"filter","sink"));
   assert(rr_compound_graph_expose(auxdef,auxcat,"OUT",true,"filter","src"));
   assert(rr_compound_graph_expose(auxdef,auxcat,"CUTOFF",false,"filter","cv:cutoff"));
   assert(rr_compound_graph_expose(auxdef,auxcat,"NOTES",false,"filter","midi:input"));
   assert(rr_compound_catalog_publish(auxcat,"user.native.aux",1,
      auxdef,error,sizeof(error)));
   assert(rr_compound_graph_add_native(auxroot,"control.knob",
      "rr-core:number","rr-core"));
   assert(rr_compound_graph_add_port(auxroot,"control.knob","value",2,0,true,false));
   assert(rr_compound_graph_add_native(auxroot,"midi.keys.ch1",
      "rr-core:midi","rr-core"));
   assert(rr_compound_graph_add_port(auxroot,"midi.keys.ch1","midi",9,0,true,false));
   assert(rr_compound_graph_add_instance(auxroot,"ic_native","user.native.aux"));
   assert(!rr_compound_graph_connect(auxroot,auxcat,
      "control.knob","value","ic_native","NOTES"));
   assert(!rr_compound_graph_connect(auxroot,auxcat,
      "midi.keys.ch1","midi","ic_native","CUTOFF"));
   assert(rr_compound_graph_connect(auxroot,auxcat,
      "control.knob","value","ic_native","CUTOFF"));
   assert(rr_compound_graph_connect(auxroot,auxcat,
      "midi.keys.ch1","midi","ic_native","NOTES"));
   assert(rr_compound_graph_wire_count(auxroot)==2);
   rr_compound_graph_free(auxroot);
   rr_compound_catalog_free(auxcat);

   /* All supported signal classes are legal INSIDE a specialized LV2
    * page; this graph contract does not imply every native plugin executes
    * every class. The parent is allowed ONLY the exposed IC pins. */
   rr_compound_catalog_t *typedcat=rr_compound_catalog_new();
   rr_compound_graph_t *typedinside=rr_compound_graph_new();
   rr_compound_graph_t *typedparent=rr_compound_graph_new();
   assert(typedcat && typedinside && typedparent);
   assert(rr_compound_graph_set_page_type(typedinside,RR_COMPOUND_PAGE_LV2));
   assert(rr_compound_graph_add_native(typedinside,"origin",
      "lv2:urn:example:source","lv2"));
   assert(rr_compound_graph_add_native(typedinside,"receiver",
      "lv2:urn:example:destination","lv2"));
   const uint32_t signal_types[]={1,2,3,4,5,6,7,8,9,0x1001u};
   for(size_t t=0;t<G_N_ELEMENTS(signal_types);t++) {
      char pin[32],exported[32];
      g_snprintf(pin,sizeof(pin),"signal_%u",signal_types[t]);
      g_snprintf(exported,sizeof(exported),"PUBLIC_%u",signal_types[t]);
      const uint32_t clock=(signal_types[t]==3 ||
          signal_types[t]==7 || signal_types[t]==8)?48000:0;
      assert(rr_compound_graph_add_port(typedinside,"origin",pin,
                                       signal_types[t],clock,true,false));
      assert(rr_compound_graph_add_port(typedinside,"receiver",pin,
                                       signal_types[t],clock,false,false));
      assert(rr_compound_graph_connect(typedinside,typedcat,
         "origin",pin,"receiver",pin));
      assert(rr_compound_graph_expose(typedinside,typedcat,exported,
                                      true,"origin",pin));
   }
   assert(rr_compound_catalog_publish(typedcat,"user.all.wires",1,
      typedinside,error,sizeof(error)));
   assert(rr_compound_graph_add_instance(typedparent,"ic_one",
      "user.all.wires"));
   assert(rr_compound_graph_add_instance(typedparent,"ic_two",
      "user.all.wires"));
   assert(rr_compound_graph_add_native(typedparent,"external",
      "rr-core:source","rr-core"));
   for(size_t t=0;t<G_N_ELEMENTS(signal_types);t++) {
      char pin[32],exported[32];
      g_snprintf(pin,sizeof(pin),"signal_%u",signal_types[t]);
      g_snprintf(exported,sizeof(exported),"PUBLIC_%u",signal_types[t]);
      const uint32_t clock=(signal_types[t]==3 ||
          signal_types[t]==7 || signal_types[t]==8)?48000:0;
      assert(rr_compound_graph_add_port(typedparent,"external",pin,
                                       signal_types[t],clock,false,true));
      assert(rr_compound_graph_connect(typedparent,typedcat,
         "ic_one",exported,"external",pin));
      assert(!rr_compound_graph_connect(typedparent,typedcat,
         "origin",pin,"external",pin)); /* private node inaccessible */
   }
   assert(rr_compound_graph_wire_count(typedparent)==G_N_ELEMENTS(signal_types));
   /* NUMBER and other non-PCM inputs have explicit cv_fan-in too. */
   rr_compound_graph_t *cv_fan=rr_compound_graph_new();
   assert(cv_fan && rr_compound_graph_set_page_type(cv_fan,RR_COMPOUND_PAGE_LV2));
   assert(rr_compound_graph_add_native(cv_fan,"a","lv2:urn:example:a","lv2"));
   assert(rr_compound_graph_add_native(cv_fan,"b","lv2:urn:example:b","lv2"));
   assert(rr_compound_graph_add_native(cv_fan,"c","lv2:urn:example:c","lv2"));
   assert(rr_compound_graph_add_port(cv_fan,"a","cv:out",2,0,true,false));
   assert(rr_compound_graph_add_port(cv_fan,"b","cv:out",2,0,true,false));
   assert(rr_compound_graph_add_port(cv_fan,"c","cv:in",2,0,false,false));
   assert(rr_compound_graph_connect(cv_fan,typedcat,"a","cv:out","c","cv:in"));
   assert(!rr_compound_graph_connect(cv_fan,typedcat,"b","cv:out","c","cv:in"));
   assert(rr_compound_graph_set_input_mix(cv_fan,"c","cv:in",true));
   assert(rr_compound_graph_connect(cv_fan,typedcat,"b","cv:out","c","cv:in"));
   assert(!rr_compound_graph_set_input_mix(cv_fan,"c","cv:in",false));
   assert(rr_compound_graph_disconnect(cv_fan,"b","cv:out","c","cv:in"));
   assert(rr_compound_graph_set_input_mix(cv_fan,"c","cv:in",false));
   rr_compound_graph_free(cv_fan);
   rr_compound_graph_free(typedparent);
   rr_compound_catalog_free(typedcat);

   rr_compound_catalog_text_free(serialized);
   rr_compound_catalog_free(restored);
   rr_compound_catalog_free(cat);
   puts("compound graph tests passed");
   return 0;
}
