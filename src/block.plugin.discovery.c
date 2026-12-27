// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/block.plugin.discovery.h>
#include <gmodule.h>
#include <string.h>
#include <stdlib.h>
struct rr_block_plugin_stage { GModule *module; const rr_block_plugin_api_v1_t *api; };
static void candidate_free(gpointer data) {
   rr_block_plugin_candidate_t *c=data;
   if(c){ g_free(c->path); g_free(c); }
}
static gboolean slug_valid(const char *s) {
   if(!s || !g_ascii_isalnum(*s))return FALSE;
   for(;*s;s++)if(!g_ascii_isalnum(*s) && *s!='-')return FALSE;
   return TRUE;
}
static gboolean parse_version(const char *s,guint *v,const char **end) {
   if(!g_ascii_isdigit(*s))return FALSE;
   guint64 n=0;
   const char *p=s;
   do {
      n=n*10+(*p-'0');
      if(n>G_MAXUINT)return FALSE;
      p++;
   }while(g_ascii_isdigit(*p));
   if(p-s>1 && *s=='0')return FALSE;
   *v=(guint)n;*end=p;return TRUE;
}
static gint compare_candidates(gconstpointer a,gconstpointer b) {
   const rr_block_plugin_candidate_t *x=*(rr_block_plugin_candidate_t * const *)a;
   const rr_block_plugin_candidate_t *y=*(rr_block_plugin_candidate_t * const *)b;
   if(x->major!=y->major)return x->major>y->major?-1:1;
   if(x->minor!=y->minor)return x->minor>y->minor?-1:1;
   if(x->patch!=y->patch)return x->patch>y->patch?-1:1;
   return g_strcmp0(x->path,y->path);
}
GPtrArray *rr_block_plugin_discover(const char *directory,const char *slug) {
   GPtrArray *out=g_ptr_array_new_with_free_func(candidate_free);
   if(!directory || !g_path_is_absolute(directory) || !slug_valid(slug))
      return out;
   GDir *d=g_dir_open(directory,0,NULL);
   if(!d)return out;
   char *prefix=g_strdup_printf("rrblock-%s-",slug);
   const char *name;
   while((name=g_dir_read_name(d))) {
      if(!g_str_has_prefix(name,prefix))continue;
      const char *p=name+strlen(prefix),*end;
      guint major,minor,patch;
      if(!parse_version(p,&major,&end) || *end!='.' ||
         !parse_version(end+1,&minor,&end) || *end!='.' ||
         !parse_version(end+1,&patch,&end))continue;
      char *suffix=g_strdup_printf(".%s",G_MODULE_SUFFIX);
      gboolean match=!strcmp(end,suffix);
      g_free(suffix);
      if(!match)continue;
      char *path=g_build_filename(directory,name,NULL);
      /* Do not follow symlinks, including a link to a file outside the
       * approved module directory. A directory may itself be configured
       * by an administrator; permission policy belongs to its owner. */
      if(g_file_test(path,G_FILE_TEST_IS_SYMLINK) ||
         !g_file_test(path,G_FILE_TEST_IS_REGULAR)) {g_free(path);continue;}
      rr_block_plugin_candidate_t *c=g_new0(rr_block_plugin_candidate_t,1);
      c->path=path;c->major=major;c->minor=minor;c->patch=patch;
      g_ptr_array_add(out,c);
   }
   g_free(prefix);g_dir_close(d);
   g_ptr_array_sort(out,compare_candidates);
   return out;
}
static gboolean validate_api(const rr_block_plugin_api_v1_t *api,const char *expected) {
   if(!api || api->abi_version!=RR_BLOCK_PLUGIN_ABI_VERSION ||
      api->struct_size!=sizeof(*api) || !api->provider_id ||
      !*api->provider_id || !api->provider_version ||
      (expected && strcmp(api->provider_id,expected)) ||
      !api->classes || !api->class_count || api->class_count>256 ||
      !api->create || !api->process || !api->destroy ||
      !api->save_state || !api->load_state)return FALSE;
   for(guint i=0;i<api->class_count;i++) {
      const rr_block_plugin_class_v1_t *c=&api->classes[i];
      if(!c->type_id || !*c->type_id || !c->ports ||
         !c->port_count || c->port_count>128 ||
         !c->rate_min || c->rate_min>c->rate_max)return FALSE;
      for(guint j=0;j<i;j++)if(!strcmp(c->type_id,api->classes[j].type_id))
         return FALSE;
      for(guint j=0;j<c->port_count;j++) {
         const rr_block_plugin_port_v1_t *p=&c->ports[j];
         if(!p->id || !*p->id || !p->channels ||
            p->signal<RR_BLOCK_PLUGIN_PCM_F32 ||
            p->signal>RR_BLOCK_PLUGIN_BOOLEAN)return FALSE;
         for(guint k=0;k<j;k++)if(!strcmp(p->id,c->ports[k].id))
            return FALSE;
      }
   }
   return TRUE;
}
rr_block_plugin_stage_t *rr_block_plugin_stage_open(
   const char *path,const char *expected_provider,char **error_message) {
   if(error_message)*error_message=NULL;
   if(!path || !g_path_is_absolute(path) ||
      g_file_test(path,G_FILE_TEST_IS_SYMLINK) ||
      !g_file_test(path,G_FILE_TEST_IS_REGULAR) || !g_module_supported()) {
      if(error_message)*error_message=g_strdup("Invalid or unavailable native module file");
      return NULL;
   }
   GModule *m=g_module_open(path,G_MODULE_BIND_LOCAL);
   if(!m) {
      if(error_message)*error_message=g_strdup(g_module_error());
      return NULL;
   }
   rr_block_plugin_entry_v1_fn entry=NULL;
   if(!g_module_symbol(m,"rr_block_plugin_entry_v1",(gpointer*)&entry) || !entry ||
      !validate_api(entry(RR_BLOCK_PLUGIN_ABI_VERSION),expected_provider)) {
      if(error_message)*error_message=g_strdup("Incompatible ABI, provider ID or port descriptors");
      g_module_close(m);
      return NULL;
   }
   rr_block_plugin_stage_t *stage=g_new0(rr_block_plugin_stage_t,1);
   stage->module=m;stage->api=entry(RR_BLOCK_PLUGIN_ABI_VERSION);
   return stage;
}
rr_block_plugin_stage_t *rr_block_plugin_stage_best(
   const char *directory,const char *slug,
   const char *expected_provider,char **error_message) {
   if(error_message)*error_message=NULL;
   GPtrArray *candidates=rr_block_plugin_discover(directory,slug);
   rr_block_plugin_stage_t *best=NULL;
   char *last_error=NULL;
   for(guint i=0;i<candidates->len;i++) {
      const rr_block_plugin_candidate_t *c=g_ptr_array_index(candidates,i);
      char *error=NULL;
      rr_block_plugin_stage_t *stage=rr_block_plugin_stage_open(
         c->path,expected_provider,&error);
      if(stage) {
         /* Version in the filename and the provider descriptor must
          * agree. Rejected candidates are never published. */
         char *version=g_strdup_printf("%u.%u.%u",c->major,c->minor,c->patch);
         if(!strcmp(stage->api->provider_version,version))
            best=stage;
         else {
            rr_block_plugin_stage_close(stage);
            g_free(error);
            error=g_strdup("Provider version does not match module filename");
         }
         g_free(version);
      }
      if(best) {g_free(error);break;}
      g_free(last_error);last_error=error;
   }
   if(!best && error_message)
      *error_message=last_error ? g_strdup(last_error) :
         g_strdup("No compatible versioned block provider found");
   g_free(last_error);
   g_ptr_array_unref(candidates);
   return best;
}
const rr_block_plugin_api_v1_t *rr_block_plugin_stage_api(
   const rr_block_plugin_stage_t *stage) {return stage?stage->api:NULL;}
void rr_block_plugin_stage_close(rr_block_plugin_stage_t *stage) {
   if(!stage)return;
   /* Only a never-published stage may be closed. The live graph must
    * retain the handle across the whole callback-draining transaction. */
   g_module_close(stage->module);g_free(stage);
}
