// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/block.registry.h>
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
