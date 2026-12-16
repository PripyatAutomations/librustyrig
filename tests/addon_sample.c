// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/addon.h>
#include <string.h>
static bool describe(void *owner,const char *instance,const char *name,
                     rr_property_descriptor_t *out) {
   (void)owner;
   if(strcmp(instance,"addon.sample") || strcmp(name,"enabled")) return false;
   *out=(rr_property_descriptor_t){.name="enabled",.label="Enabled",
      .type=VAL_BOOL,.readable=true,.writable=false};
   return true;
}
static bool foreach(void *owner,const char *instance,rr_property_iter_fn visit,void *user) {
   rr_property_descriptor_t desc={0};
   return describe(owner,instance,"enabled",&desc) && visit(&desc,user);
}
static bool read_value(void *owner,const char *instance,const char *name,
                       rr_property_snapshot_t *out) {
   rr_property_descriptor_t desc={0};
   if(!describe(owner,instance,name,&desc)) return false;
   *out=(rr_property_snapshot_t){.value_type=VAL_BOOL,
      .value.i=1,.known=true,.available=true,.observed=true};
   return true;
}
static const rr_block_property_provider_t provider={
   .foreach=foreach,.describe=describe,.read=read_value
};
static bool resolve(const char *instance,void *userdata,rr_block_property_binding_t *out) {
   (void)userdata;
   if(strcmp(instance,"addon.sample")) return false;
   *out=(rr_block_property_binding_t){.provider=&provider};
   return true;
}
bool rr_addon_init_v1(const rr_addon_host_v1_t *host) {
   if(!host || host->abi_major != RR_ADDON_ABI_MAJOR ||
      host->struct_size < sizeof(*host) ||
      !host->register_type || !host->register_properties) return false;
   const rr_block_descriptor_t type={
      .plugin_id="org.example:test/processor",.label="Test processor",
      .category=RR_BLOCK_DSP,.description="Add-on ABI fixture"
   };
   return host->register_type(host->context,&type) &&
      host->register_properties(host->context,resolve,NULL);
}
