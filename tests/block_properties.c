// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/block.registry.h>
#include <librustyrig/audio.route.model.h>
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

static const rr_property_descriptor_t descriptors[]={
   {.name="frequency",.type=VAL_ULLONG,.readable=true,.writable=true,
      .has_min=true,.has_max=true,.minimum={.ull=9007199254740993ULL},
      .maximum={.ull=9007199254740995ULL}},
   {.name="momentary",.type=VAL_BOOL,.readable=true,.writable=true},
   {.name="style",.type=VAL_STR,.readable=true,.writable=true,.enum_values="toggle rocker button"},
   {.name="status",.type=VAL_INT,.readable=true},
   {.name="unavailable",.type=VAL_INT,.readable=true}
};
typedef struct {unsigned writes,transactions;} state_t;
static bool foreach(void *owner,const char *id,rr_property_iter_fn visit,void *user) {
   (void)owner;
   if(strcmp(id,"test")) return false;
   for(size_t i=0;i<sizeof(descriptors)/sizeof(*descriptors);i++)
      if(!visit(&descriptors[i],user)) return false;
   return true;
}
static bool describe(void *owner,const char *id,const char *name,rr_property_descriptor_t *out) {
   (void)owner;
   if(strcmp(id,"test")) return false;
   for(size_t i=0;i<sizeof(descriptors)/sizeof(*descriptors);i++)
      if(!strcmp(name,descriptors[i].name)) {*out=descriptors[i];return true;}
   return false;
}
static bool read_value(void *owner,const char *id,const char *name,rr_property_snapshot_t *out) {
   rr_property_descriptor_t d;
   if(!describe(owner,id,name,&d)) return false;
   *out=(rr_property_snapshot_t){.value_type=d.type,.known=true,.available=true,.observed=true};
   if(!strcmp(name,"frequency")) out->value.ull=9007199254740993ULL;
   else if(!strcmp(name,"style")) out->value.s="rocker";
   else if(!strcmp(name,"unavailable")) out->available=false;
   return true;
}
static rr_control_result_t write_value(void *owner,const char *id,const char *name,val_type_t type,
   const dict_value_t *value,rr_block_property_complete_fn complete,void *user) {
   (void)id;(void)name;(void)type;(void)value;(void)complete;(void)user;
   ((state_t *)owner)->writes++;
   return RR_CONTROL_OK;
}
static rr_control_result_t configure(void *owner,const char *id,const dict *changes,
   rr_block_property_complete_fn complete,void *user) {
   (void)id;(void)changes;(void)complete;(void)user;
   ((state_t *)owner)->transactions++;
   return RR_CONTROL_OK;
}
static void test_document_property_provider(void) {
   rr_audio_route_document_t *doc=calloc(1,sizeof(*doc));
   assert(doc);
   rr_audio_route_document_init(doc);
   doc->tone_count=1;
   rr_audio_route_tone_t *tone=&doc->tones[0];
   strcpy(tone->id,"test_tone");
   tone->frequency_hz=2600.f;
   tone->tolerance_hz=50.f;
   tone->threshold_dbfs=-40.f;
   tone->purity=.65f;
   assert(rr_audio_route_tone_valid(tone));
   const rr_block_property_provider_t *p=&rr_audio_route_document_property_provider;
   rr_property_descriptor_t descriptor={0};
   assert(p->describe(doc,"tone.test_tone","frequency_hz",&descriptor));
   assert(descriptor.type==VAL_DOUBLE && descriptor.writable);
   assert(descriptor.minimum.d==100. && descriptor.maximum.d==7000.);
   assert(!p->describe(doc,"tone.missing","frequency_hz",&descriptor));
   dict *values=rr_block_properties_get(p,doc,"tone.test_tone");
   assert(values && dict_get_type(values,"frequency_hz")==VAL_DOUBLE);
   assert(dict_get_double(values,"frequency_hz",0)==2600.);
   dict_free(values);
   dict *changes=dict_new();
   assert(changes);
   assert(!dict_add_double(changes,"frequency_hz",3100.));
   assert(!dict_add_double(changes,"purity",.8));
   assert(rr_block_properties_configure(p,doc,"tone.test_tone",changes,NULL,NULL)==RR_CONTROL_OK);
   assert(tone->frequency_hz==3100.f);
   assert(fabs(tone->purity-.8f)<.000001f);
   assert(!dict_add_double(changes,"purity",2.));
   assert(rr_block_properties_configure(p,doc,"tone.test_tone",changes,NULL,NULL)==RR_CONTROL_INVALID);
   assert(tone->frequency_hz==3100.f);
   assert(fabs(tone->purity-.8f)<.000001f);
   dict_free(changes);
   assert(rr_block_property_set(p,doc,"tone.test_tone","threshold_dbfs",VAL_DOUBLE,
      &(dict_value_t){.d=-50.},NULL,NULL)==RR_CONTROL_OK);
   assert(tone->threshold_dbfs==-50.f);
   free(doc);
}
int main(void) {
   test_document_property_provider();
   state_t state={0};
   rr_block_property_provider_t provider={.foreach=foreach,.describe=describe,.read=read_value,.write=write_value};
   dict *snapshot=rr_block_properties_get(&provider,&state,"test");
   assert(snapshot);
   assert(dict_get_type(snapshot,"frequency")==VAL_ULLONG);
   assert(dict_get_ullong(snapshot,"frequency",0)==9007199254740993ULL);
   assert(dict_get_type(snapshot,"momentary")==VAL_BOOL);
   assert(!strcmp(dict_get(snapshot,"style",""),"rocker"));
   assert(!dict_get(snapshot,"unavailable",NULL));
   dict_free(snapshot);
   assert(rr_block_property_set(&provider,&state,"test","frequency",VAL_ULLONG,
      &(dict_value_t){.ull=9007199254740992ULL},NULL,NULL)==RR_CONTROL_INVALID);
   assert(rr_block_property_set(&provider,&state,"test","momentary",VAL_INT,
      &(dict_value_t){.i=1},NULL,NULL)==RR_CONTROL_TYPE_MISMATCH);
   assert(rr_block_property_set(&provider,&state,"test","style",VAL_STR,
      &(dict_value_t){.s="rock"},NULL,NULL)==RR_CONTROL_INVALID);
   assert(rr_block_property_set(&provider,&state,"test","status",VAL_INT,
      &(dict_value_t){.i=1},NULL,NULL)==RR_CONTROL_READ_ONLY);
   assert(state.writes==0);
   dict *changes=dict_new();
   assert(!dict_add_bool(changes,"momentary",true));
   assert(!dict_add(changes,"style","rocker"));
   assert(rr_block_properties_configure(&provider,&state,"test",changes,NULL,NULL)==RR_CONTROL_UNSUPPORTED);
   assert(state.writes==0);
   provider.configure=configure;
   assert(!dict_add(changes,"style","invalid"));
   assert(rr_block_properties_configure(&provider,&state,"test",changes,NULL,NULL)==RR_CONTROL_INVALID);
   assert(state.transactions==0);
   assert(!dict_add(changes,"style","toggle"));
   assert(rr_block_properties_configure(&provider,&state,"test",changes,NULL,NULL)==RR_CONTROL_OK);
   assert(state.transactions==1);
   dict_free(changes);
   return 0;
}
