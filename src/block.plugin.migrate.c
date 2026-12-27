// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/block.plugin.migrate.h>
#include <string.h>
struct rr_block_plugin_migration {
   const rr_block_plugin_api_v1_t *replacement;
   void **instances;
   size_t count;
};
static const rr_block_plugin_class_v1_t *class_find(
   const rr_block_plugin_api_v1_t *api,const char *type) {
   if(!api || !type)return NULL;
   for(guint i=0;i<api->class_count;i++)
      if(!strcmp(api->classes[i].type_id,type))return &api->classes[i];
   return NULL;
}
static bool compatible(const rr_block_plugin_class_v1_t *a,
                       const rr_block_plugin_class_v1_t *b,
                       const rr_block_plugin_instance_v1_t *cfg) {
   if(!a || !b || !cfg || !cfg->rate || !cfg->channels ||
      a->port_count!=b->port_count || cfg->rate<a->rate_min ||
      cfg->rate>a->rate_max || cfg->rate<b->rate_min ||
      cfg->rate>b->rate_max)return false;
   /* Port order is deliberately irrelevant; saved edges use stable IDs. */
   for(guint i=0;i<a->port_count;i++) {
      const rr_block_plugin_port_v1_t *port=&a->ports[i];
      bool found=false;
      for(guint j=0;j<b->port_count;j++) {
         const rr_block_plugin_port_v1_t *other=&b->ports[j];
         if(strcmp(port->id,other->id))continue;
         if(port->signal!=other->signal || port->output!=other->output ||
            port->channels!=other->channels)return false;
         found=true;
         break;
      }
      if(!found)return false;
   }
   return true;
}
void rr_block_plugin_migration_free(rr_block_plugin_migration_t *plan) {
   if(!plan)return;
   for(size_t i=0;i<plan->count;i++)
      if(plan->instances[i])
         plan->replacement->destroy(plan->instances[i]);
   g_free(plan->instances);
   g_free(plan);
}
size_t rr_block_plugin_migration_count(const rr_block_plugin_migration_t *plan) {
   return plan?plan->count:0;
}
void *rr_block_plugin_migration_take(rr_block_plugin_migration_t *plan,size_t index) {
   if(!plan || index>=plan->count)return NULL;
   void *instance=plan->instances[index];
   plan->instances[index]=NULL;
   return instance;
}
rr_block_plugin_migration_t *rr_block_plugin_migration_prepare(
   const rr_block_plugin_stage_t *old_stage,
   const rr_block_plugin_stage_t *next_stage,
   const rr_block_plugin_migration_source_t *sources,
   size_t count,char **error_message) {
   if(error_message)*error_message=NULL;
   const rr_block_plugin_api_v1_t *old=rr_block_plugin_stage_api(old_stage);
   const rr_block_plugin_api_v1_t *next=rr_block_plugin_stage_api(next_stage);
   if(!old || !next || !sources || !count || count>1024 ||
      strcmp(old->provider_id,next->provider_id)) {
      if(error_message)*error_message=g_strdup("Provider identity or instance list invalid");
      return NULL;
   }
   rr_block_plugin_migration_t *plan=g_new0(rr_block_plugin_migration_t,1);
   plan->replacement=next;
   plan->instances=g_new0(void*,count);
   plan->count=count;
   uint8_t *buffer=g_malloc(RR_BLOCK_PLUGIN_MAX_STATE_BYTES);
   bool success=true;
   const char *failure="Module state migration failed";
   for(size_t i=0;i<count;i++) {
      const rr_block_plugin_migration_source_t *s=&sources[i];
      if(!s->old_instance || !s->type_id || !s->config.instance_id ||
         !compatible(class_find(old,s->type_id),
                     class_find(next,s->type_id),&s->config)) {
         success=false; failure="Block class, port signature or rate changed";
         break;
      }
      rr_block_plugin_state_v1_t state={.bytes=buffer,
                              .capacity=RR_BLOCK_PLUGIN_MAX_STATE_BYTES};
      if(!old->save_state(s->old_instance,&state) ||
         !state.format_version || !state.length ||
         state.length>state.capacity) {
         success=false;failure="Cannot serialize existing block state";
         break;
      }
      void *instance=next->create(s->type_id,&s->config);
      if(!instance || !next->load_state(instance,&state)) {
         if(instance)next->destroy(instance);
         success=false;failure="Replacement rejected saved block state";
         break;
      }
      plan->instances[i]=instance;
   }
   g_free(buffer);
   if(!success) {
      if(error_message)*error_message=g_strdup(failure);
      rr_block_plugin_migration_free(plan);
      return NULL;
   }
   return plan;
}
