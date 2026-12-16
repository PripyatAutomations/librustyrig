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
   if(!p || !p->name) {c->failed=true;return false;}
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
const rr_block_property_provider_t rr_audio_route_document_property_provider={
   .foreach=tone_foreach,.describe=tone_describe,.read=tone_read,
   .write=tone_write,.configure=tone_configure
};
