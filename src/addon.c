// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/addon.h>
#include <gmodule.h>
#include <glib.h>
#include <string.h>
struct resolver_entry {
   rr_block_property_resolver_fn resolver;
   void *userdata;
   rr_block_property_registration_t *registration;
};
struct rr_addon {
   GModule *module;
   GPtrArray *resolvers, *types;
};
static GMutex addon_lock;
static GPtrArray *loaded_addons;
static bool staging_resolver(void *context,rr_block_property_resolver_fn fn,void *userdata) {
   rr_addon_t *addon=context;
   if(!addon || !fn || addon->resolvers->len >= 128) return false;
   struct resolver_entry *entry=g_new0(struct resolver_entry,1);
   entry->resolver=fn;
   entry->userdata=userdata;
   g_ptr_array_add(addon->resolvers,entry);
   return true;
}
static void free_type(gpointer ptr) {
   rr_block_descriptor_t *d=ptr;
   if(!d) return;
   g_free((char *)d->plugin_id);
   g_free((char *)d->label);
   g_free((char *)d->description);
   g_free(d);
}
static bool staging_type(void *context,const rr_block_descriptor_t *desc) {
   rr_addon_t *addon=context;
   if(!addon || !desc || !desc->plugin_id || !*desc->plugin_id ||
      !desc->label || (unsigned)desc->category >= RR_BLOCK_CATEGORY_COUNT ||
      addon->types->len >= 256 || rr_block_builtin_find(desc->plugin_id))
      return false;
   for(guint i=0;i<addon->types->len;i++) {
      const rr_block_descriptor_t *existing=g_ptr_array_index(addon->types,i);
      if(!strcmp(existing->plugin_id,desc->plugin_id)) return false;
   }
   rr_block_descriptor_t *copy=g_new0(rr_block_descriptor_t,1);
   copy->plugin_id=g_strdup(desc->plugin_id);
   copy->label=g_strdup(desc->label);
   copy->description=g_strdup(desc->description ? desc->description : "");
   copy->category=desc->category;
   g_ptr_array_add(addon->types,copy);
   return true;
}
static void discard_addon(rr_addon_t *addon) {
   if(!addon) return;
   if(addon->resolvers) g_ptr_array_free(addon->resolvers,TRUE);
   if(addon->types) g_ptr_array_free(addon->types,TRUE);
   if(addon->module) g_module_close(addon->module);
   g_free(addon);
}
rr_addon_t *rr_addon_load(const char *path,char **error_message) {
   if(error_message) *error_message=NULL;
   if(!path || !g_path_is_absolute(path) || !g_module_supported()) {
      if(error_message) *error_message=g_strdup("An absolute module path and GModule support are required");
      return NULL;
   }
   GModule *module=g_module_open(path,G_MODULE_BIND_LOCAL);
   if(!module) {
      if(error_message) *error_message=g_strdup(g_module_error());
      return NULL;
   }
   rr_addon_init_v1_fn entry=NULL;
   if(!g_module_symbol(module,"rr_addon_init_v1",(gpointer *)&entry) || !entry) {
      if(error_message) *error_message=g_strdup("Missing rr_addon_init_v1 entrypoint");
      g_module_close(module);
      return NULL;
   }
   rr_addon_t *addon=g_new0(rr_addon_t,1);
   addon->module=module;
   addon->resolvers=g_ptr_array_new_with_free_func(g_free);
   addon->types=g_ptr_array_new_with_free_func(free_type);
   const rr_addon_host_v1_t host={
      .struct_size=sizeof(host),.abi_major=RR_ADDON_ABI_MAJOR,.abi_minor=0,
      .context=addon,.register_properties=staging_resolver,
      .register_type=staging_type
   };
   if(!entry(&host)) {
      if(error_message) *error_message=g_strdup("Add-on rejected host ABI or initialization failed");
      discard_addon(addon);
      return NULL;
   }
   g_mutex_lock(&addon_lock);
   bool valid=true;
   if(loaded_addons) for(guint i=0;valid && i<addon->types->len;i++) {
      const rr_block_descriptor_t *type=g_ptr_array_index(addon->types,i);
      for(guint j=0;valid && j<loaded_addons->len;j++) {
         rr_addon_t *existing=g_ptr_array_index(loaded_addons,j);
         for(guint k=0;k<existing->types->len;k++) {
            const rr_block_descriptor_t *prior=g_ptr_array_index(existing->types,k);
            if(!strcmp(prior->plugin_id,type->plugin_id)) {
               valid=false;break;
            }
         }
      }
   }
   if(!valid) {
      g_mutex_unlock(&addon_lock);
      if(error_message) *error_message=g_strdup("Duplicate add-on type ID");
      discard_addon(addon);
      return NULL;
   }
   /* Publish only after successful initialization and duplicate checks.
    * Modules are never dlclosed while a property callback can be borrowed. */
   for(guint i=0;i<addon->resolvers->len;i++) {
      struct resolver_entry *res=g_ptr_array_index(addon->resolvers,i);
      res->registration=rr_block_property_register(res->resolver,res->userdata);
   }
   if(!loaded_addons) loaded_addons=g_ptr_array_new();
   g_ptr_array_add(loaded_addons,addon);
   g_mutex_unlock(&addon_lock);
   return addon;
}
const rr_block_descriptor_t *rr_addon_type_find(const char *plugin_id) {
   if(!plugin_id) return NULL;
   const rr_block_descriptor_t *found=rr_block_builtin_find(plugin_id);
   if(found) return found;
   g_mutex_lock(&addon_lock);
   if(loaded_addons) for(guint i=0;!found && i<loaded_addons->len;i++) {
      rr_addon_t *addon=g_ptr_array_index(loaded_addons,i);
      for(guint j=0;j<addon->types->len;j++) {
         const rr_block_descriptor_t *type=g_ptr_array_index(addon->types,j);
         if (!strcmp(type->plugin_id,plugin_id)) {
            found=type;
            break;
         }
      }
   }
   g_mutex_unlock(&addon_lock);
   return found;
}
bool rr_addon_unload(rr_addon_t *addon) {
   (void)addon;
   return false; /* Fail closed: old consumers still borrow callback pointers. */
}
