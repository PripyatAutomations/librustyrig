// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/block.registry.h>
#include <librustyrig/audio.route.model.h>
#include <math.h>

static bool scalar_type(val_type_t type) {
   switch(type) {
      case VAL_STR: case VAL_INT: case VAL_UINT: case VAL_LONG: case VAL_ULONG:
      case VAL_LLONG: case VAL_ULLONG: case VAL_FLOAT: case VAL_DOUBLE:
      case VAL_BOOL: case VAL_CHAR: return true;
      default: return false;
   }
}
static int copy_value(dict *d,const char *key,val_type_t type,const dict_value_t *v) {
   switch(type) {
      case VAL_STR: return v->s ? dict_add(d,key,v->s) : -1;
      case VAL_INT: return dict_add_int(d,key,v->i);
      case VAL_UINT: return dict_add_uint(d,key,v->ui);
      case VAL_LONG: return dict_add_long(d,key,v->l);
      case VAL_ULONG: return dict_add_ulong(d,key,v->ul);
      case VAL_LLONG: return dict_add_llong(d,key,v->ll);
      case VAL_ULLONG: return dict_add_ullong(d,key,v->ull);
      case VAL_FLOAT: return dict_add_float(d,key,v->f);
      case VAL_DOUBLE: return dict_add_double(d,key,v->d);
      case VAL_BOOL: return dict_add_bool(d,key,v->i!=0);
      case VAL_CHAR: return dict_add_char(d,key,v->c);
      default: return -1;
   }
}
static bool enum_contains(const char *choices,const char *value) {
   if (!choices) return true;
   const size_t length=strlen(value);
   while(*choices) {
      while(*choices==' ') choices++;
      const char *end=strchr(choices,' ');
      size_t n=end?(size_t)(end-choices):strlen(choices);
      if(n && n==length && !memcmp(choices,value,n)) return true;
      if(!end) break;
      choices=end+1;
   }
   return false;
}
rr_control_result_t rr_block_property_validate(const rr_property_descriptor_t *p,
   val_type_t type,const dict_value_t *v) {
   if(!p || !v) return RR_CONTROL_INVALID;
   if(!p->writable) return RR_CONTROL_READ_ONLY;
   if(type!=p->type || !scalar_type(type)) return RR_CONTROL_TYPE_MISMATCH;
   /* Compare native types, including 64-bit unsigned integers. Step is
    * an editor increment, not a quantization rule. */
#define RANGE(member) do { \
   if((p->has_min && v->member<p->minimum.member) || \
      (p->has_max && v->member>p->maximum.member)) return RR_CONTROL_INVALID; \
} while(0)
   switch(type) {
      case VAL_STR:
         if(!v->s || !enum_contains(p->enum_values,v->s)) return RR_CONTROL_INVALID;
         break;
      case VAL_BOOL: if(v->i!=0 && v->i!=1) return RR_CONTROL_INVALID; break;
      case VAL_INT: RANGE(i); break;
      case VAL_UINT: RANGE(ui); break;
      case VAL_LONG: RANGE(l); break;
      case VAL_ULONG: RANGE(ul); break;
      case VAL_LLONG: RANGE(ll); break;
      case VAL_ULLONG: RANGE(ull); break;
      case VAL_CHAR: RANGE(c); break;
      case VAL_FLOAT: if(!isfinite(v->f)) return RR_CONTROL_INVALID; RANGE(f); break;
      case VAL_DOUBLE: if(!isfinite(v->d)) return RR_CONTROL_INVALID; RANGE(d); break;
      default: return RR_CONTROL_TYPE_MISMATCH;
   }
#undef RANGE
   return RR_CONTROL_OK;
}
typedef struct {
   const rr_block_property_provider_t *provider;
   void *owner;
   const char *instance;
   dict *values;
   bool failed;
} collect_t;
static bool collect_one(const rr_property_descriptor_t *p,void *user) {
   collect_t *c=user;
   if (!p || !p->name) {
      c->failed=true;
      return false;
   }
   if(!p->readable) return true;
   rr_property_snapshot_t snap={0};
   if(!c->provider->read(c->owner,c->instance,p->name,&snap)) {
      c->failed=true;return false;
   }
   if(!snap.known || !snap.available) return true;
   if(snap.value_type!=p->type || copy_value(c->values,p->name,snap.value_type,&snap.value)) {
      c->failed=true;return false;
   }
   return true;
}
dict *rr_block_properties_get(const rr_block_property_provider_t *p,void *owner,const char *id) {
   if(!p || !p->foreach || !p->read || !id) return NULL;
   collect_t c={.provider=p,.owner=owner,.instance=id,.values=dict_new()};
   if(!c.values) return NULL;
   if(!p->foreach(owner,id,collect_one,&c) || c.failed) {
      dict_free(c.values);return NULL;
   }
   return c.values;
}
static rr_control_result_t validate_one(const rr_block_property_provider_t *p,void *owner,
   const char *id,const char *name,val_type_t type,const dict_value_t *value) {
   rr_property_descriptor_t d={0};
   if(!p || !p->describe || !id || !name) return RR_CONTROL_INVALID;
   if(!p->describe(owner,id,name,&d)) return RR_CONTROL_NOT_FOUND;
   return rr_block_property_validate(&d,type,value);
}
rr_control_result_t rr_block_property_set(const rr_block_property_provider_t *p,void *owner,
   const char *id,const char *name,val_type_t type,const dict_value_t *v,
   rr_block_property_complete_fn complete,void *user) {
   rr_control_result_t result=validate_one(p,owner,id,name,type,v);
   if(result!=RR_CONTROL_OK) return result;
   if(!p->write) return RR_CONTROL_UNSUPPORTED;
   return p->write(owner,id,name,type,v,complete,user);
}
rr_control_result_t rr_block_properties_configure(const rr_block_property_provider_t *p,void *owner,
   const char *id,const dict *changes,rr_block_property_complete_fn complete,void *user) {
   if(!p || !id || !changes) return RR_CONTROL_INVALID;
   /* dict_enumerate_typed predates const-correctness; it only reads. */
   int rank=0; const char *name=NULL,*single_name=NULL;
   val_type_t type=VAL_END,single_type=VAL_END;
   dict_value_t value={0},single_value={0};
   size_t count=0;
   while((rank=dict_enumerate_typed((dict *)changes,rank,&name,&value,&type))>=0) {
      rr_control_result_t result=validate_one(p,owner,id,name,type,&value);
      if(result!=RR_CONTROL_OK) return result;
      single_name=name;single_type=type;single_value=value;count++;
   }
   if(!count) return RR_CONTROL_OK;
   if(p->configure) return p->configure(owner,id,changes,complete,user);
   if(count==1 && p->write) return p->write(owner,id,single_name,single_type,&single_value,complete,user);
   return RR_CONTROL_UNSUPPORTED;
}

/* Document-owned graph block properties. Mutation only changes the staged
 * document. The server's authenticated, revisioned audio-routing-put path
 * remains the sole way to activate and persist a changed document. */
static rr_audio_route_tone_t *graph_tone(rr_audio_route_document_t *doc,const char *id) {
   if(!doc || !id || strncmp(id,"tone.",5)) return NULL;
   for(unsigned i=0;i<doc->tone_count;i++)
      if(!strcmp(doc->tones[i].id,id+5)) return &doc->tones[i];
   return NULL;
}
typedef struct {const char *name,*label;double min,max,step;const char *unit;} tone_field_t;
static const tone_field_t tone_fields[]={
   {"frequency_hz","Frequency",100.,7000.,1.,"Hz"},
   {"tolerance_hz","Tolerance",5.,500.,1.,"Hz"},
   {"threshold_dbfs","Threshold",-100.,0.,1.,"dBFS"},
   {"purity","Minimum purity",0.,1.,.05,NULL}
};
static int tone_field(const char *name) {
   if(!name) return -1;
   for(unsigned i=0;i<sizeof(tone_fields)/sizeof(*tone_fields);i++)
      if(!strcmp(name,tone_fields[i].name)) return (int)i;
   return -1;
}
static bool tone_describe(void *owner,const char *id,const char *name,rr_property_descriptor_t *out) {
   int n=tone_field(name);
   if(!graph_tone(owner,id)||n<0||!out) return false;
   *out=(rr_property_descriptor_t){.name=tone_fields[n].name,.type=VAL_DOUBLE,
      .readable=true,.writable=true,.unit=tone_fields[n].unit,
      .label=tone_fields[n].label,
      .has_min=true,.has_max=true,.has_step=true};
   out->minimum.d=tone_fields[n].min;
   out->maximum.d=tone_fields[n].max;
   out->step.d=tone_fields[n].step;
   return true;
}
static bool tone_foreach(void *owner,const char *id,rr_property_iter_fn cb,void *user) {
   if(!graph_tone(owner,id)||!cb) return false;
   for(unsigned i=0;i<sizeof(tone_fields)/sizeof(*tone_fields);i++) {
      rr_property_descriptor_t descriptor;
      if(!tone_describe(owner,id,tone_fields[i].name,&descriptor)||!cb(&descriptor,user)) break;
   }
   return true;
}
static double tone_value(const rr_audio_route_tone_t *t,int field) {
   switch(field) {
      case 0:return t->frequency_hz;
      case 1:return t->tolerance_hz;
      case 2:return t->threshold_dbfs;
      default:return t->purity;
   }
}
static void tone_assign(rr_audio_route_tone_t *t,int field,double value) {
   switch(field) {
      case 0:t->frequency_hz=(float)value;break;
      case 1:t->tolerance_hz=(float)value;break;
      case 2:t->threshold_dbfs=(float)value;break;
      case 3:t->purity=(float)value;break;
   }
}
static bool tone_read(void *owner,const char *id,const char *name,rr_property_snapshot_t *out) {
   rr_audio_route_tone_t *tone=graph_tone(owner,id);
   int field=tone_field(name);
   if(!tone||field<0||!out) return false;
   *out=(rr_property_snapshot_t){.value_type=VAL_DOUBLE,.known=true,
      .available=true,.observed=true};
   out->value.d=tone_value(tone,field);
   return true;
}
static rr_control_result_t tone_configure(void *owner,const char *id,const dict *changes,
   rr_block_property_complete_fn complete,void *user) {
   (void)complete;(void)user;
   rr_audio_route_tone_t *tone=graph_tone(owner,id);
   if(!tone||!changes) return RR_CONTROL_NOT_FOUND;
   rr_audio_route_tone_t copy=*tone;
   int rank=0;
   const char *key=NULL;
   dict_value_t v={0};
   val_type_t type=VAL_END;
   while((rank=dict_enumerate_typed((dict *)changes,rank,&key,&v,&type))>=0) {
      rr_property_descriptor_t desc;
      int field=tone_field(key);
      if(field<0||!tone_describe(owner,id,key,&desc)) return RR_CONTROL_NOT_FOUND;
      rr_control_result_t result=rr_block_property_validate(&desc,type,&v);
      if(result!=RR_CONTROL_OK) return result;
      tone_assign(&copy,field,v.d);
   }
   if(!rr_audio_route_tone_valid(&copy)) return RR_CONTROL_INVALID;
   *tone=copy;
   return RR_CONTROL_OK;
}
static rr_control_result_t tone_write(void *owner,const char *id,const char *name,
   val_type_t type,const dict_value_t *v,rr_block_property_complete_fn complete,void *user) {
   if(!name||!v) return RR_CONTROL_INVALID;
   dict *changes=dict_new();
   if(!changes) return RR_CONTROL_BACKEND_FAILED;
   rr_control_result_t result=RR_CONTROL_TYPE_MISMATCH;
   if(type==VAL_DOUBLE && !dict_add_double(changes,name,v->d))
      result=tone_configure(owner,id,changes,complete,user);
   dict_free(changes);
   return result;
}
static bool graph_document_foreach(void *,const char *,rr_property_iter_fn,void *);
static bool graph_document_describe(void *,const char *,const char *,rr_property_descriptor_t *);
static bool graph_document_read(void *,const char *,const char *,rr_property_snapshot_t *);
static rr_control_result_t graph_document_write(void *,const char *,const char *,
   val_type_t,const dict_value_t *,rr_block_property_complete_fn,void *);
static rr_control_result_t graph_document_configure(void *,const char *,const dict *,
   rr_block_property_complete_fn,void *);
const rr_block_property_provider_t rr_audio_route_document_property_provider={
   .foreach=graph_document_foreach,.describe=graph_document_describe,
   .read=graph_document_read,.write=graph_document_write,
   .configure=graph_document_configure
};

/* Other server-document families use their serialized v6 block IDs. Field
 * offsets refer to the authoritative graph document, not GTK widget state. */
#include <stddef.h>
#include <stdlib.h>
#include <errno.h>
#include <limits.h>
typedef struct {
   const char *name,*label,*unit;
   val_type_t type;
   size_t offset,capacity;
   double minimum,maximum,step;
   bool writable;
} graph_field_t;
#define GF_BOOL(T,member,name,label) {name,label,NULL,VAL_BOOL,offsetof(T,member),0,0,1,1,true}
#define GF_UINT(T,member,name,label,min,max) {name,label,NULL,VAL_UINT,offsetof(T,member),0,min,max,1,true}
#define GF_DOUBLE(T,member,name,label,min,max) {name,label,NULL,VAL_DOUBLE,offsetof(T,member),0,min,max,1,true}
#define GF_STRING(T,member,name,label,write) {name,label,NULL,VAL_STR,offsetof(T,member),sizeof(((T *)0)->member),0,0,0,write}
static const graph_field_t graph_rig_fields[]={
   GF_BOOL(rr_audio_route_rig_t,rtp_enabled,"rtp_enabled","Allow RTP (RX/TX transport)"),
   GF_BOOL(rr_audio_route_rig_t,state.remote_rx,"remote_rx","Remote RX"),
   GF_BOOL(rr_audio_route_rig_t,state.serial_rx,"serial_rx","Serial RX"),
   GF_UINT(rr_audio_route_rig_t,state.remote_gain_percent,"remote_gain_percent","Remote RX gain",0,200),
   GF_UINT(rr_audio_route_rig_t,state.serial_gain_percent,"serial_gain_percent","Serial RX gain",0,200),
   GF_BOOL(rr_audio_route_rig_t,state.capture_to_rx,"capture_to_rx","Capture to RX"),
   GF_BOOL(rr_audio_route_rig_t,state.tx_playback,"tx_playback","TX playback"),
   GF_BOOL(rr_audio_route_rig_t,state.playback_to_device,"playback_to_device","Playback to device"),
   GF_BOOL(rr_audio_route_rig_t,state.modem_input_enabled,"modem_input_enabled","Modem input"),
   GF_BOOL(rr_audio_route_rig_t,state.ptt_control_enabled,"ptt_control_enabled","PTT wiring enabled"),
   GF_BOOL(rr_audio_route_rig_t,state.talkback_to_codec,"talkback_to_codec","Talkback to codec"),
   GF_BOOL(rr_audio_route_rig_t,state.talkback_to_serial,"talkback_to_serial","Talkback to serial"),
   GF_BOOL(rr_audio_route_rig_t,state.capture_monitor,"capture_monitor","Capture monitor"),
   GF_BOOL(rr_audio_route_rig_t,state.aux_to_transport,"aux_to_transport","Auxiliary to transport"),
   GF_BOOL(rr_audio_route_rig_t,state.aux_to_playback,"aux_to_playback","Auxiliary to playback"),
   GF_UINT(rr_audio_route_rig_t,capture_channel,"capture_channel","Capture channel",0,2),
   GF_UINT(rr_audio_route_rig_t,playback_channels,"playback_channels","Playback channels",0,8),
   GF_UINT(rr_audio_route_rig_t,playback_left_channel,"playback_left_channel","Left playback channel",0,7),
   GF_UINT(rr_audio_route_rig_t,playback_right_channel,"playback_right_channel","Right playback channel",0,7),
   GF_STRING(rr_audio_route_rig_t,capture_device,"capture_device","Capture device",true),
   GF_STRING(rr_audio_route_rig_t,playback_device,"playback_device","Playback device",true),
   GF_STRING(rr_audio_route_rig_t,source_endpoint,"source_endpoint","Source endpoint",true),
   GF_STRING(rr_audio_route_rig_t,sink_endpoint,"sink_endpoint","Sink endpoint",true),
   GF_STRING(rr_audio_route_rig_t,frequency_source_rig,"frequency_source_rig","Frequency source",true),
   GF_STRING(rr_audio_route_rig_t,mode_source_rig,"mode_source_rig","Mode source",true),
   GF_STRING(rr_audio_route_rig_t,key_source,"key_source","KEY source",true)
};
static const graph_field_t graph_modem_fields[]={
   GF_STRING(rr_audio_route_modem_t,rig_uuid,"rig_uuid","Rig UUID",false),
   GF_STRING(rr_audio_route_modem_t,name,"name","Worker",false),
   GF_BOOL(rr_audio_route_modem_t,network,"network","Network audio"),
   GF_BOOL(rr_audio_route_modem_t,playback,"playback","Playback audio"),
   GF_BOOL(rr_audio_route_modem_t,hq_input,"hq_input","HQ input"),
   GF_BOOL(rr_audio_route_modem_t,inherit_routing,"inherit_routing","Inherit routing"),
   GF_BOOL(rr_audio_route_modem_t,placed,"placed","Placed"),
   GF_DOUBLE(rr_audio_route_modem_t,x,"x","X position",0,100000),
   GF_DOUBLE(rr_audio_route_modem_t,y,"y","Y position",0,100000)
};
static const graph_field_t graph_sink_fields[]={
   GF_STRING(rr_audio_route_sink_node_t,name,"name","Output device",true),
   GF_UINT(rr_audio_route_sink_node_t,sample_rate_hz,"sample_rate_hz","Sample rate",0,48000),
   GF_UINT(rr_audio_route_sink_node_t,channels,"channels","Channels",0,8),
   GF_DOUBLE(rr_audio_route_sink_node_t,x,"x","X position",0,100000),
   GF_DOUBLE(rr_audio_route_sink_node_t,y,"y","Y position",0,100000)
};
static const graph_field_t graph_sdr_fields[]={
   GF_STRING(rr_audio_route_sdr_t,name,"name","SDR receiver",false),
   GF_BOOL(rr_audio_route_sdr_t,edges[0],"source_to_mix","Source to mixer"),
   GF_BOOL(rr_audio_route_sdr_t,edges[1],"mix_to_codec","Mixer to codec"),
   GF_BOOL(rr_audio_route_sdr_t,edges[2],"codec_to_transport","Codec to transport"),
   GF_STRING(rr_audio_route_sdr_t,frequency_source_rig,"frequency_source_rig","Frequency source",true),
   GF_STRING(rr_audio_route_sdr_t,mode_source_rig,"mode_source_rig","Mode source",true)
};
static const graph_field_t graph_trunk_fields[]={
   GF_STRING(rr_audio_route_trunk_t,id,"id","Pair ID",false),
   GF_STRING(rr_audio_route_trunk_t,label,"label","Label",true),
   {"page_a","Page A",NULL,VAL_UINT,offsetof(rr_audio_route_trunk_t,page[0]),0,1,RR_AUDIO_ROUTE_MAX_PAGES,1,false},
   {"page_b","Page B",NULL,VAL_UINT,offsetof(rr_audio_route_trunk_t,page[1]),0,1,RR_AUDIO_ROUTE_MAX_PAGES,1,false},
   GF_DOUBLE(rr_audio_route_trunk_t,x[0],"x_a","X position A",0,100000),
   GF_DOUBLE(rr_audio_route_trunk_t,y[0],"y_a","Y position A",0,100000),
   GF_DOUBLE(rr_audio_route_trunk_t,x[1],"x_b","X position B",0,100000),
   GF_DOUBLE(rr_audio_route_trunk_t,y[1],"y_b","Y position B",0,100000)
};
static const graph_field_t graph_addon_fields[]={
   GF_STRING(rr_audio_route_addon_t,plugin_id,"plugin_id","Implementation",false),
   GF_STRING(rr_audio_route_addon_t,state,"state","Serialized state",true),
   GF_DOUBLE(rr_audio_route_addon_t,x,"x","X position",0,100000),
   GF_DOUBLE(rr_audio_route_addon_t,y,"y","Y position",0,100000)
};
static const graph_field_t graph_capture_fields[]={
   GF_STRING(rr_audio_route_capture_node_t,name,"name","Input device",true),
   GF_UINT(rr_audio_route_capture_node_t,sample_rate_hz,"sample_rate_hz","Sample rate",0,48000),
   GF_UINT(rr_audio_route_capture_node_t,channels,"channels","Channels",0,2),
   GF_UINT(rr_audio_route_capture_node_t,sink_ref,"sink_ref","Output reference",0,RR_AUDIO_ROUTE_MAX_SINKS),
   GF_UINT(rr_audio_route_capture_node_t,virtual_slot,"virtual_slot","Virtual slot",0,RR_AUDIO_ROUTE_MAX_VIRTUAL_DEVICES),
   GF_DOUBLE(rr_audio_route_capture_node_t,x,"x","X position",0,100000),
   GF_DOUBLE(rr_audio_route_capture_node_t,y,"y","Y position",0,100000)
};
#undef GF_BOOL
#undef GF_UINT
#undef GF_DOUBLE
#undef GF_STRING
typedef struct {
   void *instance;
   const graph_field_t *fields;
   size_t count,instance_size;
} graph_block_t;
static bool graph_index(const char *id,const char *prefix,unsigned limit,unsigned *out) {
   size_t size=strlen(prefix);
   if(strncmp(id,prefix,size)||!id[size]) return false;
   errno=0;
   char *end=NULL;
   unsigned long index=strtoul(id+size,&end,10);
   if(errno||end==id+size||*end||index>=limit) return false;
   *out=(unsigned)index;
   return true;
}
static bool graph_block_find(rr_audio_route_document_t *doc,const char *id,graph_block_t *out) {
   if(!doc||!id||!out) return false;
   memset(out,0,sizeof(*out));
   if(!strncmp(id,"addon.",6)) {
      for(unsigned j=0;j<doc->addon_count;j++)
         if(!strcmp(id+6,doc->addons[j].id)) {
            *out=(graph_block_t){&doc->addons[j],graph_addon_fields,
               sizeof(graph_addon_fields)/sizeof(*graph_addon_fields),
               sizeof(doc->addons[j])};
            return true;
         }
   }
   if(!strncmp(id,"rig.",4)) {
      for(unsigned i=0;i<doc->rig_count;i++) if(!strcmp(id+4,doc->rigs[i].uuid)) {
         *out=(graph_block_t){&doc->rigs[i],graph_rig_fields,
            sizeof(graph_rig_fields)/sizeof(*graph_rig_fields),sizeof(doc->rigs[i])};
         return true;
      }
   }
   unsigned i;
#define INDEX_BLOCK(prefix,count,array,fields) \
   if(graph_index(id,prefix,doc->count,&i)) { \
      *out=(graph_block_t){&doc->array[i],fields,sizeof(fields)/sizeof(*(fields)),sizeof(doc->array[i])}; \
      return true; \
   }
   INDEX_BLOCK("modem.",modem_count,modems,graph_modem_fields)
   INDEX_BLOCK("sink.",sink_count,sinks,graph_sink_fields)
   INDEX_BLOCK("capture.",capture_count,captures,graph_capture_fields)
   INDEX_BLOCK("sdr.",sdr_count,sdrs,graph_sdr_fields)
   INDEX_BLOCK("trunk.",trunk_count,trunks,graph_trunk_fields)
#undef INDEX_BLOCK
   return false;
}
static const graph_field_t *graph_field_find(const graph_block_t *block,const char *name) {
   if(!name||!block) return NULL;
   for(size_t i=0;i<block->count;i++)
      if(!strcmp(block->fields[i].name,name)) return &block->fields[i];
   return NULL;
}
static bool graph_document_describe(void *owner,const char *id,const char *name,rr_property_descriptor_t *out) {
   if(tone_field(name)>=0 && graph_tone(owner,id)) return tone_describe(owner,id,name,out);
   graph_block_t block;
   if(!graph_block_find(owner,id,&block)||!out) return false;
   const graph_field_t *field=graph_field_find(&block,name);
   if(!field) return false;
   *out=(rr_property_descriptor_t){.name=field->name,.label=field->label,
      .unit=field->unit,.type=field->type,.readable=true,.writable=field->writable};
   if(field->type==VAL_UINT || field->type==VAL_DOUBLE) {
      out->has_min=out->has_max=out->has_step=true;
      if(field->type==VAL_UINT) {
         out->minimum.ui=(unsigned)field->minimum;
         out->maximum.ui=(unsigned)field->maximum;
         out->step.ui=(unsigned)field->step;
      } else {
         out->minimum.d=field->minimum;
         out->maximum.d=field->maximum;
         out->step.d=field->step;
      }
   }
   return true;
}
static bool graph_document_foreach(void *owner,const char *id,rr_property_iter_fn cb,void *user) {
   if(!owner||!id||!cb) return false;
   if(graph_tone(owner,id)) return tone_foreach(owner,id,cb,user);
   graph_block_t block;
   if(!graph_block_find(owner,id,&block)) return false;
   for(size_t i=0;i<block.count;i++) {
      rr_property_descriptor_t d;
      if(!graph_document_describe(owner,id,block.fields[i].name,&d)) return false;
      if(!cb(&d,user)) break;
   }
   return true;
}
static bool graph_document_read(void *owner,const char *id,const char *name,rr_property_snapshot_t *out) {
   if(graph_tone(owner,id)) return tone_read(owner,id,name,out);
   graph_block_t block;
   if(!graph_block_find(owner,id,&block)||!out) return false;
   const graph_field_t *field=graph_field_find(&block,name);
   if(!field) return false;
   const char *base=(const char *)block.instance+field->offset;
   *out=(rr_property_snapshot_t){.value_type=field->type,.known=true,
      .available=true,.observed=true};
   switch(field->type) {
      case VAL_BOOL: out->value.i=*(const bool *)base;break;
      case VAL_UINT: out->value.ui=*(const unsigned *)base;break;
      case VAL_DOUBLE: out->value.d=*(const double *)base;break;
      case VAL_STR: out->value.s=base;break;
      default: return false;
   }
   return true;
}
static rr_control_result_t graph_document_configure(void *owner,const char *id,const dict *changes,
   rr_block_property_complete_fn complete,void *user) {
   if(graph_tone(owner,id)) return tone_configure(owner,id,changes,complete,user);
   (void)complete;(void)user;
   rr_audio_route_document_t *doc=owner;
   graph_block_t live;
   if(!graph_block_find(doc,id,&live)) return RR_CONTROL_NOT_FOUND;
   if(!changes) return RR_CONTROL_INVALID;
   rr_audio_route_document_t *staged=malloc(sizeof(*staged));
   if(!staged) return RR_CONTROL_BACKEND_FAILED;
   memcpy(staged,doc,sizeof(*staged));
   graph_block_t block;
   if (!graph_block_find(staged,id,&block)) {
      free(staged);
      return RR_CONTROL_NOT_FOUND;
   }
   int rank=0;
   const char *name=NULL;
   dict_value_t value={0};
   val_type_t type=VAL_END;
   rr_control_result_t result=RR_CONTROL_OK;
   while((rank=dict_enumerate_typed((dict *)changes,rank,&name,&value,&type))>=0) {
      rr_property_descriptor_t desc;
      const graph_field_t *field=graph_field_find(&block,name);
      if(!field||!graph_document_describe(staged,id,name,&desc)) {
         result=RR_CONTROL_NOT_FOUND;break;
      }
      result=rr_block_property_validate(&desc,type,&value);
      if(result!=RR_CONTROL_OK) break;
      char *base=(char *)block.instance+field->offset;
      switch(type) {
         case VAL_BOOL: *(bool *)base=value.i!=0;break;
         case VAL_UINT: *(unsigned *)base=value.ui;break;
         case VAL_DOUBLE: *(double *)base=value.d;break;
         case VAL_STR:
            if(!value.s||strlen(value.s)>=field->capacity) result=RR_CONTROL_INVALID;
            else memcpy(base,value.s,strlen(value.s)+1);
            break;
         default: result=RR_CONTROL_TYPE_MISMATCH;break;
      }
      if(result!=RR_CONTROL_OK) break;
   }
   if(result==RR_CONTROL_OK && !strncmp(id,"trunk.",6)) {
      /* Preserve the existing trunk label validator and all topology rules. */
      unsigned index=0;
      if(!graph_index(id,"trunk.",staged->trunk_count,&index) ||
         !rr_audio_route_trunk_set_label(staged,index,staged->trunks[index].label))
         result=RR_CONTROL_INVALID;
   }
   if(result==RR_CONTROL_OK) {
      char *serialized=rr_audio_route_document_format(staged);
      if(!serialized) result=RR_CONTROL_INVALID;
      else {
         memcpy(live.instance,block.instance,block.instance_size);
         g_free(serialized);
      }
   }
   free(staged);
   return result;
}
static rr_control_result_t graph_document_write(void *owner,const char *id,const char *name,
   val_type_t type,const dict_value_t *value,rr_block_property_complete_fn complete,void *user) {
   if(graph_tone(owner,id)) return tone_write(owner,id,name,type,value,complete,user);
   if(!value||!name) return RR_CONTROL_INVALID;
   dict *changes=dict_new();
   if(!changes) return RR_CONTROL_BACKEND_FAILED;
   int result=-1;
   switch(type) {
      case VAL_BOOL: result=dict_add_bool(changes,name,value->i!=0);break;
      case VAL_UINT: result=dict_add_uint(changes,name,value->ui);break;
      case VAL_DOUBLE: result=dict_add_double(changes,name,value->d);break;
      case VAL_STR: result=dict_add(changes,name,value->s);break;
      default:break;
   }
   rr_control_result_t status=result==0?
      graph_document_configure(owner,id,changes,complete,user):RR_CONTROL_TYPE_MISMATCH;
   dict_free(changes);
   return status;
}

/* Shared, unbounded provider registry. No per-family dispatch belongs in
 * scripting or the GTK client. Resolve only while a component is loaded. */
#include <glib.h>
struct rr_block_property_registration {
   rr_block_property_resolver_fn resolver;
   void *userdata;
   rr_block_property_scope_t scope;
   bool active;
};
static GList *property_registrations;
static unsigned property_resolve_depth;
static GRecMutex property_registration_lock;
static gsize property_registration_initialized;
static void property_registration_init(void) {
   if(g_once_init_enter(&property_registration_initialized)) {
      g_rec_mutex_init(&property_registration_lock);
      g_once_init_leave(&property_registration_initialized,1);
   }
}
rr_block_property_registration_t *rr_block_property_register_scoped(
   rr_block_property_scope_t scope,rr_block_property_resolver_fn resolver,void *userdata) {
   if(!resolver || (scope!=RR_BLOCK_PROPERTY_LOCAL && scope!=RR_BLOCK_PROPERTY_REMOTE)) return NULL;
   rr_block_property_registration_t *registration=g_new0(rr_block_property_registration_t,1);
   if(!registration) return NULL;
   registration->resolver=resolver;
   registration->scope=scope;
   registration->userdata=userdata;
   registration->active=true;
   property_registration_init();
   g_rec_mutex_lock(&property_registration_lock);
   property_registrations=g_list_append(property_registrations,registration);
   g_rec_mutex_unlock(&property_registration_lock);
   return registration;
}
rr_block_property_registration_t *rr_block_property_register(
   rr_block_property_resolver_fn resolver,void *userdata) {
   return rr_block_property_register_scoped(RR_BLOCK_PROPERTY_LOCAL,resolver,userdata);
}
void rr_block_property_unregister(rr_block_property_registration_t *registration) {
   if(!registration) return;
   property_registration_init();
   g_rec_mutex_lock(&property_registration_lock);
   GList *node=g_list_find(property_registrations,registration);
   if(node) {
      registration->active=false;
      if(!property_resolve_depth) {
         property_registrations=g_list_delete_link(property_registrations,node);
         g_free(registration);
      }
   }
   g_rec_mutex_unlock(&property_registration_lock);
}
bool rr_block_property_resolve_scoped(rr_block_property_scope_t scope,const char *instance,rr_block_property_binding_t *out) {
   if(!out) return false;
   *out=(rr_block_property_binding_t){0};
   if(!instance||!*instance || (unsigned)scope>RR_BLOCK_PROPERTY_ANY) return false;
   property_registration_init();
   g_rec_mutex_lock(&property_registration_lock);
   bool found=false;
   property_resolve_depth++;
   for(GList *node=property_registrations;node;node=node->next) {
      rr_block_property_registration_t *registration=node->data;
      if(!registration->active || (scope!=RR_BLOCK_PROPERTY_ANY && registration->scope!=scope)) continue;
      rr_block_property_binding_t candidate={0};
      if(registration->resolver(instance,registration->userdata,&candidate) &&
         registration->active && candidate.provider && candidate.provider->foreach &&
         candidate.provider->describe && candidate.provider->read) {
         *out=candidate;
         found=true;
         break;
      }
   }
   if(!--property_resolve_depth) {
      for(GList *node=property_registrations;node;) {
         GList *next=node->next;
         rr_block_property_registration_t *registration=node->data;
         if(!registration->active) {
            property_registrations=g_list_delete_link(property_registrations,node);
            g_free(registration);
         }
         node=next;
      }
   }
   g_rec_mutex_unlock(&property_registration_lock);
   return found;
}

bool rr_block_property_resolve(const char *instance,rr_block_property_binding_t *out) {
   return rr_block_property_resolve_scoped(RR_BLOCK_PROPERTY_ANY,instance,out);
}
bool rr_block_property_access_begin(const char *instance,rr_block_property_binding_t *out) {
   property_registration_init();
   g_rec_mutex_lock(&property_registration_lock);
   if(!rr_block_property_resolve(instance,out)) {
      g_rec_mutex_unlock(&property_registration_lock);
      return false;
   }
   property_resolve_depth++;
   return true;
}
void rr_block_property_access_end(void) {
   property_registration_init();
   /* Caller must own an acquired lease on this thread. */
   if(property_resolve_depth) {
      if(!--property_resolve_depth) {
         for(GList *node=property_registrations;node;) {
            GList *next=node->next;
            rr_block_property_registration_t *registration=node->data;
            if(!registration->active) {
               property_registrations=g_list_delete_link(property_registrations,node);
               g_free(registration);
            }
            node=next;
         }
      }
   }
   g_rec_mutex_unlock(&property_registration_lock);
}
