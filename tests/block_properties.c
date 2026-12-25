// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/block.registry.h>
#include <librustyrig/audio.route.model.h>
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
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
      if (!strcmp(name,descriptors[i].name)) {
         *out=descriptors[i];
         return true;
      }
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
static void test_other_server_document_blocks(void) {
   rr_audio_route_document_t *doc=calloc(1,sizeof(*doc));
   assert(doc);
   rr_audio_route_document_init(doc);
   const char *rig_uuid="7d0836f6-6314-45e0-a002-000000000001";
   rr_audio_route_rig_t *rig=rr_audio_route_document_ensure(doc,rig_uuid);
   assert(rig && rig->rtp_enabled); /* Old graphs retain RTP by default. */
   rr_audio_route_modem_t *modem=rr_audio_route_document_modem(doc,rig_uuid,"test-fwdsp",true);
   assert(modem);
   doc->sink_count=1;
   strcpy(doc->sinks[0].name,"alsa_output.mock");
   doc->sinks[0].sample_rate_hz=48000;
   doc->sinks[0].channels=2;
   doc->capture_count=1;
   strcpy(doc->captures[0].name,"alsa_input.mock");
   doc->captures[0].sample_rate_hz=48000;
   doc->captures[0].channels=2;
   /* Both sides belong to the same explicit server sound-card block. */
   doc->captures[0].sink_ref=1;
   char *initial=rr_audio_route_document_format(doc);
   assert(initial);
   g_free(initial);
   const rr_block_property_provider_t *p=&rr_audio_route_document_property_provider;
   char rig_id[80];
   snprintf(rig_id,sizeof(rig_id),"rig.%s",rig_uuid);
   rr_property_descriptor_t descriptor={0};
   assert(p->describe(doc,rig_id,"remote_gain_percent",&descriptor));
   assert(descriptor.type==VAL_UINT);
   assert(descriptor.maximum.ui==200);
   assert(p->describe(doc,rig_id,"rtp_enabled",&descriptor));
   assert(descriptor.type==VAL_BOOL && descriptor.writable);
   assert(rr_block_property_set(p,doc,rig_id,"rtp_enabled",VAL_BOOL,
      &(dict_value_t){.i=0},NULL,NULL)==RR_CONTROL_OK);
   assert(!rig->rtp_enabled);
   char *rtp_serialized=rr_audio_route_document_format(doc);
   assert(rtp_serialized);
   rr_audio_route_document_t *rtp_restored=calloc(1,sizeof(*rtp_restored));
   assert(rtp_restored && rr_audio_route_document_parse(rtp_serialized,rtp_restored,NULL,0));
   assert(rtp_restored->rig_count==1 && !rtp_restored->rigs[0].rtp_enabled);
   g_free(rtp_serialized);
   free(rtp_restored);
   assert(rr_block_property_set(p,doc,rig_id,"remote_gain_percent",VAL_UINT,
      &(dict_value_t){.ui=75},NULL,NULL)==RR_CONTROL_OK);
   assert(rig->state.remote_gain_percent==75);
   dict *bad=dict_new();
   assert(bad);
   assert(!dict_add_uint(bad,"remote_gain_percent",60));
   assert(!dict_add_uint(bad,"playback_channels",3));
   assert(rr_block_properties_configure(p,doc,rig_id,bad,NULL,NULL)==RR_CONTROL_INVALID);
   assert(rig->state.remote_gain_percent==75);
   dict_free(bad);
   rr_property_snapshot_t state={0};
   assert(p->read(doc,rig_id,"remote_gain_percent",&state));
   assert(state.value_type==VAL_UINT && state.value.ui==75);
   assert(rr_block_property_set(p,doc,"modem.0","playback",VAL_BOOL,
      &(dict_value_t){.i=1},NULL,NULL)==RR_CONTROL_OK);
   assert(modem->playback);
   assert(rr_block_property_set(p,doc,"modem.0","name",VAL_STR,
      &(dict_value_t){.s="another"},NULL,NULL)==RR_CONTROL_READ_ONLY);
   assert(rr_block_property_set(p,doc,"sink.0","channels",VAL_UINT,
      &(dict_value_t){.ui=6},NULL,NULL)==RR_CONTROL_OK);
   assert(doc->sinks[0].channels==6);
   assert(rr_block_property_set(p,doc,"capture.0","x",VAL_DOUBLE,
      &(dict_value_t){.d=30.},NULL,NULL)==RR_CONTROL_OK);
   assert(doc->captures[0].x==30.);
   /* SDR and trunk descriptors share the exact same document-backed path. */
   doc->sdr_count=1;
   strcpy(doc->sdrs[0].name,"sdr0.slice0");
   doc->trunk_count=1;
   strcpy(doc->trunks[0].id,"test_trunk");
   strcpy(doc->trunks[0].label,"SPARE");
   doc->trunks[0].page[0]=doc->trunks[0].page[1]=1;
   assert(p->describe(doc,"sdr.0","source_to_mix",&descriptor));
   assert(descriptor.type==VAL_BOOL);
   assert(rr_block_property_set(p,doc,"sdr.0","source_to_mix",VAL_BOOL,
      &(dict_value_t){.i=1},NULL,NULL)==RR_CONTROL_OK);
   assert(doc->sdrs[0].edges[0]);
   assert(p->describe(doc,"trunk.0","label",&descriptor));
   assert(rr_block_property_set(p,doc,"trunk.0","label",VAL_STR,
      &(dict_value_t){.s="Audio bus"},NULL,NULL)==RR_CONTROL_OK);
   assert(!strcmp(doc->trunks[0].label,"Audio bus"));
   assert(rr_block_property_set(p,doc,"trunk.0","page_a",VAL_UINT,
      &(dict_value_t){.ui=1},NULL,NULL)==RR_CONTROL_READ_ONLY);
   assert(!p->describe(doc,"sink.12","channels",&descriptor));
   dict *snapshot=rr_block_properties_get(p,doc,"modem.0");
   assert(snapshot && dict_get_type(snapshot,"network")==VAL_BOOL);
   dict_free(snapshot);
   free(doc);
}

typedef struct {
   const char *instance;
   const rr_block_property_provider_t *provider;
   unsigned calls;
} registry_fixture_t;
static bool registry_fixture_resolve(const char *id,void *user,rr_block_property_binding_t *out) {
   registry_fixture_t *fixture=user;
   fixture->calls++;
   if(strcmp(id,fixture->instance)) return false;
   *out=(rr_block_property_binding_t){.provider=fixture->provider,.owner=fixture};
   return true;
}
typedef struct {
   rr_block_property_registration_t *self, *other;
   unsigned calls;
   const rr_block_property_provider_t *provider;
} unregister_fixture_t;
static bool unregister_during_resolve(const char *id,void *user,rr_block_property_binding_t *out) {
   unregister_fixture_t *fixture=user;
   (void)id;
   fixture->calls++;
   if(fixture->provider)
      *out=(rr_block_property_binding_t){.provider=fixture->provider};
   if(fixture->self) {
      rr_block_property_unregister(fixture->self);
      fixture->self=NULL;
   }
   if(fixture->other) {
      rr_block_property_unregister(fixture->other);
      fixture->other=NULL;
   }
   return fixture->provider != NULL;
}
static void test_unregister_during_resolution(void) {
   unregister_fixture_t first={0},second={0};
   first.self=rr_block_property_register(unregister_during_resolve,&first);
   second.self=rr_block_property_register(unregister_during_resolve,&second);
   assert(first.self && second.self);
   first.other=second.self;
   rr_block_property_binding_t binding={0};
   assert(!rr_block_property_resolve("missing", &binding));
   assert(first.calls==1 && second.calls==0);
   assert(!rr_block_property_resolve("missing", &binding));
   assert(first.calls==1 && second.calls==0);
   rr_block_property_provider_t provider={.foreach=foreach,.describe=describe,.read=read_value};
   unregister_fixture_t third={.provider=&provider};
   third.self=rr_block_property_register(unregister_during_resolve,&third);
   assert(third.self);
   assert(!rr_block_property_resolve("addon.unloading",&binding));
   assert(third.calls==1 && !binding.provider);
}
static void test_dynamic_property_registry(void) {
   rr_block_property_provider_t provider={.foreach=foreach,.describe=describe,.read=read_value,.write=write_value};
   registry_fixture_t a={.instance="addon.custom",.provider=&provider};
   registry_fixture_t b={.instance="test",.provider=&provider};
   rr_block_property_registration_t *first=rr_block_property_register(registry_fixture_resolve,&a);
   rr_block_property_registration_t *second=rr_block_property_register(registry_fixture_resolve,&b);
   assert(first && second);
   rr_block_property_binding_t found={0};
   assert(rr_block_property_resolve("addon.custom",&found));
   assert(found.provider==&provider && found.owner==&a);
   rr_block_property_binding_t leased={0};
   assert(rr_block_property_access_begin("addon.custom",&leased));
   assert(leased.provider==&provider && leased.owner==&a);
   rr_block_property_access_end();
   assert(rr_block_property_resolve("test",&found));
   assert(found.owner==&b);
   assert(!rr_block_property_resolve("unknown",&found));
   assert(found.provider==NULL && found.owner==NULL);
   rr_block_property_unregister(first);
   assert(!rr_block_property_resolve("addon.custom",&found));
   assert(rr_block_property_resolve("test",&found));
   rr_block_property_unregister(second);
   assert(!rr_block_property_resolve("test",&found));
}
static void test_property_owner_collision(void) {
   rr_block_property_provider_t provider={.foreach=foreach,.describe=describe,.read=read_value,.write=write_value};
   registry_fixture_t local={.instance="test",.provider=&provider};
   registry_fixture_t remote={.instance="test",.provider=&provider};
   /* Register remote first to expose any accidental global first-match. */
   rr_block_property_registration_t *r=rr_block_property_register_scoped(
      RR_BLOCK_PROPERTY_REMOTE,registry_fixture_resolve,&remote);
   rr_block_property_registration_t *l=rr_block_property_register(registry_fixture_resolve,&local);
   rr_block_property_binding_t binding={0};
   assert(r && l);
   assert(rr_block_property_resolve_scoped(RR_BLOCK_PROPERTY_LOCAL,"test",&binding));
   assert(binding.owner==&local);
   assert(rr_block_property_resolve_scoped(RR_BLOCK_PROPERTY_REMOTE,"test",&binding));
   assert(binding.owner==&remote);
   rr_block_property_unregister(l);
   assert(!rr_block_property_resolve_scoped(RR_BLOCK_PROPERTY_LOCAL,"test",&binding));
   assert(!binding.provider && !binding.owner);
   assert(rr_block_property_resolve_scoped(RR_BLOCK_PROPERTY_REMOTE,"test",&binding));
   rr_block_property_unregister(r);
}
int main(void) {
   test_property_owner_collision();
   test_dynamic_property_registry();
   test_unregister_during_resolution();
   test_document_property_provider();
   test_other_server_document_blocks();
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
