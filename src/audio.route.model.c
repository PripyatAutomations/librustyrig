// SPDX-License-Identifier: GPL-2.0-only
/* Shared PCM routing model. No server database or GTK dependencies.
 * The server owns live state; the client only validates/describes copies. */
#include <librustyrig/audio.route.model.h>
#include <librustyrig/message.route.h>
#include <librustyrig/audio.test-generators.h>
#include <librustyrig/compound.graph.h>
#include <librustyrig/audio.processors.h>
#include <librustyscript/signal.gate.h>
#include "../fwdsp/default-pipelines.h"
#include <glib.h>
#include <glib/gstdio.h>
#include <gio/gio.h>
#include <librustyaxe/json.h>
#include <librustyaxe/config.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#ifndef RR_LIBEXECDIR
#define RR_LIBEXECDIR "/usr/libexec/rustyrig"
#endif
#include <stdint.h>
#include <stdio.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* The headless built-in definitions and GUI templates share one source.
 * These are NOT implicit audio routes: they are inert named templates. */
static const rr_audio_codec_template_t rr_codec_defaults[]={
   {"pc16.rx",FWDSP_PC16_RX},
   {"pc16.tx",FWDSP_PC16_TX(FWDSP_RIG_PCM_SOURCE)},
   {"opus.rx",FWDSP_OPUS_RX},
   {"opus.tx",FWDSP_OPUS_TX(FWDSP_RIG_PCM_SOURCE)},
   {"oggv.rx",FWDSP_OGGV_RX},
   {"oggv.tx",FWDSP_OGGV_TX(FWDSP_RIG_PCM_SOURCE)},
   {"flac.rx",FWDSP_FLAC_RX},
   {"flac.tx",FWDSP_FLAC_TX(FWDSP_RIG_PCM_SOURCE)}
};
size_t rr_audio_codec_default_count(void) {
   return G_N_ELEMENTS(rr_codec_defaults);
}
bool rr_audio_codec_default_at(size_t index,rr_audio_codec_template_t *out) {
   if(!out || index>=G_N_ELEMENTS(rr_codec_defaults)) return false;
   *out=rr_codec_defaults[index];
   return true;
}

/* Versioned JSON RPC over a one-shot fwdsp subprocess. No Gst types,
 * library loading or registry initialization in either host process. */
typedef struct {
   GMainLoop *loop;
   GSubprocess *child;
   GCancellable *cancel;
   gchar *out, *err;
   GError *error;
   gboolean timed_out;
} rr_catalog_request_t;

static gboolean rr_catalog_timeout(gpointer data) {
   rr_catalog_request_t *r = data;
   r->timed_out = TRUE;
   g_subprocess_force_exit(r->child);
   g_cancellable_cancel(r->cancel);
   return G_SOURCE_REMOVE;
}

static void rr_catalog_complete(GObject *source, GAsyncResult *result, gpointer data) {
   rr_catalog_request_t *r = data;
   g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result,
      &r->out, &r->err, &r->error);
   g_main_loop_quit(r->loop);
}

static gchar *rr_catalog_worker_path(void) {
   const char *override = g_getenv("RR_FWDSP_CATALOG_PATH");
   if (override && *override) {
      return g_strdup(override);
   }
   const char *setting = cfg_get("fwdsp:path");
   if (setting && *setting && strcmp(setting, "auto")) {
      char *path = cfg_get_path("fwdsp:path");
      gchar *copy = g_strdup(path);
      free(path);
      return copy;
   }
#ifdef G_OS_WIN32
   if (g_file_test("bin/fwdsp.exe", G_FILE_TEST_EXISTS)) {
      return g_strdup("bin/fwdsp.exe");
   }
   gchar *path = g_find_program_in_path("fwdsp.exe");
   return path ? path : g_strdup("bin/fwdsp.exe");
#elif defined(__APPLE__)
   char executable[4096];
   uint32_t length = sizeof(executable);
   if (_NSGetExecutablePath(executable, &length) == 0) {
      gchar *dir = g_path_get_dirname(executable);
      const char *relative[] = {"../Helpers/fwdsp", "../libexec/rustyrig/fwdsp"};
      for (unsigned i = 0; i < G_N_ELEMENTS(relative); i++) {
         gchar *candidate = g_build_filename(dir, relative[i], NULL);
         if (g_file_test(candidate, G_FILE_TEST_IS_EXECUTABLE)) {
            g_free(dir);
            return candidate;
         }
         g_free(candidate);
      }
      g_free(dir);
   }
#endif
   return g_strdup(RR_LIBEXECDIR "/fwdsp");
}

static gchar *rr_catalog_request(const char *path, const char *command,
                                 const char *input, GError **error) {
   GSubprocessFlags flags = G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE;
   if (input) {
      flags |= G_SUBPROCESS_FLAGS_STDIN_PIPE;
   }
   GSubprocess *child = g_subprocess_new(flags, error, path, command, NULL);
   if (!child) {
      return NULL;
   }
   GMainContext *context = g_main_context_new();
   rr_catalog_request_t r = {
      .loop = g_main_loop_new(context, FALSE), .child = child,
      .cancel = g_cancellable_new()
   };
   GSource *timer = g_timeout_source_new_seconds(15);
   g_source_set_callback(timer, rr_catalog_timeout, &r, NULL);
   g_source_attach(timer, context);
   g_main_context_push_thread_default(context);
   g_subprocess_communicate_utf8_async(child, input, r.cancel, rr_catalog_complete, &r);
   g_main_loop_run(r.loop);
   g_main_context_pop_thread_default(context);
   g_source_destroy(timer);
   g_source_unref(timer);
   g_main_loop_unref(r.loop);
   g_main_context_unref(context);
   g_object_unref(r.cancel);
   if (r.timed_out) {
      g_clear_error(&r.error);
      g_set_error_literal(&r.error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, "fwdsp metadata request timed out");
   } else if (!r.error && !g_subprocess_get_successful(child)) {
      g_set_error(&r.error, G_IO_ERROR, G_IO_ERROR_FAILED, "fwdsp metadata request failed: %.512s",
         r.err && *r.err ? r.err : "worker returned a failure status");
   } else if (!r.error && (!r.out || strlen(r.out) > 32 * 1024 * 1024)) {
      g_set_error_literal(&r.error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Invalid fwdsp metadata response size");
   }
   g_object_unref(child);
   g_free(r.err);
   if (r.error) {
      g_free(r.out);
      g_propagate_error(error, r.error);
      return NULL;
   }
   return r.out;
}

static gchar *rr_pipeline_inspect_path(const char *path, const char *launch, GError **error) {
   gchar *json = rr_catalog_request(path, "--parse-pipeline-json", launch, error);
   if (!json) {
      return NULL;
   }
   dict *d = json2dict(json);
   long long nodes = d ? dict_get_llong(d, "node_count", -1) : -1;
   long long links = d ? dict_get_llong(d, "link_count", -1) : -1;
   gboolean ok = d && dict_get_llong(d, "schema", -1) == 1 &&
      nodes > 0 && nodes <= 128 && links >= 0 && links <= 512;
   if (d) {
      dict_free(d);
   }
   if (!ok) {
      g_free(json);
      g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
         "Invalid fwdsp pipeline graph response");
      return NULL;
   }
   return json;
}

static gboolean rr_pipeline_launch_valid(const char *launch, GError **error) {
   if (!launch || !*launch || strlen(launch) > 8192) {
      g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
         "Expected 1-8192 bytes of GStreamer launch text");
      return FALSE;
   }
   return TRUE;
}

/* Explicit imports get a fresh validation result. */
gchar *rr_audio_gst_pipeline_inspect(const char *launch, GError **error) {
   if (!rr_pipeline_launch_valid(launch, error)) {
      return NULL;
   }
   gchar *path = rr_catalog_worker_path();
   if (!path || !*path) {
      g_free(path);
      g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "No fwdsp worker configured");
      return NULL;
   }
   gchar *json = rr_pipeline_inspect_path(path, launch, error);
   g_free(path);
   return json;
}

/* Automatic UI refresh uses a bounded shared worker pool, not a nested GTK
 * loop or a blocking subprocess. The worker threads own only copied strings;
 * no application config or GTK object is accessed from these threads. */
typedef struct {
   gchar *json;
   gint64 expires;
   gboolean pending;
} rr_pipeline_cache_entry_t;
typedef struct {
   gchar *key, *path, *launch;
} rr_pipeline_cache_job_t;
static GMutex rr_pipeline_cache_lock;
static GHashTable *rr_pipeline_cache;
static GThreadPool *rr_pipeline_pool;

static void rr_pipeline_cache_entry_free(gpointer data) {
   rr_pipeline_cache_entry_t *entry = data;
   g_free(entry->json);
   g_free(entry);
}

static void rr_pipeline_cache_job_free(rr_pipeline_cache_job_t *job) {
   g_free(job->key);
   g_free(job->path);
   g_free(job->launch);
   g_free(job);
}

static void rr_pipeline_cache_worker(gpointer data, gpointer unused) {
   (void)unused;
   rr_pipeline_cache_job_t *job = data;
   gchar *json = rr_pipeline_inspect_path(job->path, job->launch, NULL);
   g_mutex_lock(&rr_pipeline_cache_lock);
   rr_pipeline_cache_entry_t *entry = g_hash_table_lookup(rr_pipeline_cache, job->key);
   if (entry) {
      g_free(entry->json);
      entry->json = json;
      entry->expires = g_get_monotonic_time() + (json ? 60 : 10) * G_USEC_PER_SEC;
      entry->pending = FALSE;
   } else {
      g_free(json);
   }
   g_mutex_unlock(&rr_pipeline_cache_lock);
   rr_pipeline_cache_job_free(job);
}

gchar *rr_audio_gst_pipeline_inspect_cached(const char *launch, gboolean *pending) {
   if (pending) {
      *pending = FALSE;
   }
   if (!rr_pipeline_launch_valid(launch, NULL)) {
      return NULL;
   }
   gchar *path = rr_catalog_worker_path();
   if (!path || !*path) {
      g_free(path);
      return NULL;
   }
   gchar *key = g_strdup_printf("%zu:%s%s", strlen(path), path, launch);
   g_mutex_lock(&rr_pipeline_cache_lock);
   if (!rr_pipeline_cache) {
      rr_pipeline_cache = g_hash_table_new_full(g_str_hash, g_str_equal,
         g_free, rr_pipeline_cache_entry_free);
   }
   rr_pipeline_cache_entry_t *entry = g_hash_table_lookup(rr_pipeline_cache, key);
   gint64 now = g_get_monotonic_time();
   if ((!entry || (!entry->pending && entry->expires <= now)) && !rr_pipeline_pool) {
      rr_pipeline_pool = g_thread_pool_new(rr_pipeline_cache_worker, NULL, 2, FALSE, NULL);
   }
   if (!entry && rr_pipeline_pool) {
      if (g_hash_table_size(rr_pipeline_cache) >= 64) {
         GHashTableIter iter;
         gpointer value;
         g_hash_table_iter_init(&iter, rr_pipeline_cache);
         while (g_hash_table_iter_next(&iter, NULL, &value)) {
            rr_pipeline_cache_entry_t *old = value;
            if (!old->pending) {
               g_hash_table_iter_remove(&iter);
               break;
            }
         }
      }
      if (g_hash_table_size(rr_pipeline_cache) < 64) {
         entry = g_new0(rr_pipeline_cache_entry_t, 1);
         g_hash_table_insert(rr_pipeline_cache, g_strdup(key), entry);
      }
   }
   if (entry && rr_pipeline_pool && !entry->pending && entry->expires <= now) {
      rr_pipeline_cache_job_t *job = g_new0(rr_pipeline_cache_job_t, 1);
      job->key = g_strdup(key);
      job->path = g_strdup(path);
      job->launch = g_strdup(launch);
      entry->pending = TRUE;
      /* GLib retains the queued job even if starting an additional thread
       * fails; never free the pool-owned work item in the caller. */
      g_thread_pool_push(rr_pipeline_pool, job, NULL);
   }
   if (pending && entry) {
      *pending = entry->pending;
   }
   gchar *result = entry && entry->expires > now ? g_strdup(entry->json) : NULL;
   g_mutex_unlock(&rr_pipeline_cache_lock);
   g_free(key);
   g_free(path);
   return result;
}

static const char *rr_catalog_field(dict *d, const char *prefix, const char *field) {
   char key[128];
   g_snprintf(key, sizeof(key), "%s.%s", prefix, field);
   return dict_get(d, key, "");
}

/* Keep the existing C metadata callbacks and use a private key-file
 * representation for convenient indexed access to one validated snapshot. */
static GKeyFile *rr_catalog_parse(const char *json, GError **error) {
   dict *d = json2dict(json);
   if (!d || dict_get_llong(d, "schema", -1) != 1) {
      if (d) {
         dict_free(d);
      }
      g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Unsupported fwdsp catalog schema");
      return NULL;
   }
   long long expected = dict_get_llong(d, "factory_count", -1);
   if (expected < 0 || expected > 4096) {
      dict_free(d);
      g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Invalid fwdsp factory count");
      return NULL;
   }
   GKeyFile *catalog = g_key_file_new();
   g_key_file_set_integer(catalog, "catalog", "version", 1);
   const char *fields[] = {"name", "plugin", "klass", "description", "longname", "author",
      "documentation", "version", "license", "package", "origin"};
   for (unsigned i = 0; i < (unsigned)expected; i++) {
      char prefix[48];
      g_snprintf(prefix, sizeof(prefix), "factories[%u]", i);
      const char *name = rr_catalog_field(d, prefix, "name");
      if (!*name || strlen(name) > 160 || strpbrk(name, "[]\r\n")) {
         g_key_file_unref(catalog);
         dict_free(d);
         g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Invalid or missing fwdsp factory name");
         return NULL;
      }
      char *group = g_strdup_printf("factory:%s", name);
      for (unsigned j = 0; j < G_N_ELEMENTS(fields); j++) {
         g_key_file_set_string(catalog, group, fields[j], rr_catalog_field(d, prefix, fields[j]));
      }
      char channel_key[96];
      g_snprintf(channel_key, sizeof(channel_key), "%s.mono_io", prefix);
      g_key_file_set_boolean(catalog, group, "mono_io", dict_get_bool(d, channel_key, false));
      g_snprintf(channel_key, sizeof(channel_key), "%s.stereo_io", prefix);
      g_key_file_set_boolean(catalog, group, "stereo_io", dict_get_bool(d, channel_key, false));
      unsigned pads = 0;
      for (unsigned j = 0; j < 64; j++) {
         char pad[80], key[96];
         g_snprintf(pad, sizeof(pad), "%s.pads[%u]", prefix, j);
         const char *padname = rr_catalog_field(d, pad, "name");
         if (!*padname) {
            break;
         }
         g_snprintf(key, sizeof(key), "%s.pcm", pad);
         const char *values[] = {padname, rr_catalog_field(d, pad, "direction"),
            rr_catalog_field(d, pad, "presence"), rr_catalog_field(d, pad, "caps"),
            dict_get_bool(d, key, false) ? "pcm" : ""};
         g_snprintf(key, sizeof(key), "pad%u", pads++);
         g_key_file_set_string_list(catalog, group, key, values, G_N_ELEMENTS(values));
      }
      g_key_file_set_integer(catalog, group, "pads", pads);
      g_free(group);
   }
   dict_free(d);
   return catalog;
}

GKeyFile *rr_audio_gst_catalog_snapshot(GError **error) {
   static GMutex lock;
   static gchar *cached_path, *cached_data;
   static gint64 cached_at;
   gchar *path = rr_catalog_worker_path();
   if (!path || !*path) {
      g_free(path);
      g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "No fwdsp worker configured");
      return NULL;
   }
   g_mutex_lock(&lock);
   if (!cached_data || g_strcmp0(path, cached_path) ||
       g_get_monotonic_time() - cached_at >= 60 * G_USEC_PER_SEC) {
      gchar *json = rr_catalog_request(path, "--catalog-json", NULL, error);
      GKeyFile *parsed = json ? rr_catalog_parse(json, error) : NULL;
      g_free(json);
      if (!parsed) {
         g_mutex_unlock(&lock);
         g_free(path);
         return NULL;
      }
      g_free(cached_data);
      g_free(cached_path);
      cached_data = g_key_file_to_data(parsed, NULL, NULL);
      cached_path = g_strdup(path);
      cached_at = g_get_monotonic_time();
      g_key_file_unref(parsed);
   }
   GKeyFile *result = g_key_file_new();
   if (!g_key_file_load_from_data(result, cached_data, strlen(cached_data), G_KEY_FILE_NONE, error)) {
      g_key_file_unref(result);
      result = NULL;
   }
   g_mutex_unlock(&lock);
   g_free(path);
   return result;
}

size_t rr_audio_gst_factory_foreach(rr_audio_gst_factory_visit_fn visit, void *user) {
   GKeyFile *catalog = rr_audio_gst_catalog_snapshot(NULL);
   if (!catalog) {
      return 0;
   }
   gsize n = 0;
   gchar **groups = g_key_file_get_groups(catalog, &n);
   size_t count = 0;
   for (gsize i = 0; i < n; i++) {
      if (!g_str_has_prefix(groups[i], "factory:")) {
         continue;
      }
      gchar *klass = g_key_file_get_string(catalog, groups[i], "klass", NULL);
      gchar *description = g_key_file_get_string(catalog, groups[i], "description", NULL);
      gchar *plugin = g_key_file_get_string(catalog, groups[i], "plugin", NULL);
      const rr_audio_gst_factory_info_t info = {
         .factory = groups[i] + 8, .klass = klass ? klass : "",
         .description = description ? description : "", .plugin = plugin ? plugin : ""
      };
      count++;
      bool more = !visit || visit(&info, user);
      g_free(klass);
      g_free(description);
      g_free(plugin);
      if (!more) {
         break;
      }
   }
   g_strfreev(groups);
   g_key_file_unref(catalog);
   return count;
}

size_t rr_audio_gst_pad_foreach(const char *factory, rr_audio_gst_pad_visit_fn visit, void *user) {
   if (!factory || !*factory || strlen(factory) > 160) {
      return 0;
   }
   GKeyFile *catalog = rr_audio_gst_catalog_snapshot(NULL);
   if (!catalog) {
      return 0;
   }
   gchar *group = g_strdup_printf("factory:%s", factory);
   int n = g_key_file_get_integer(catalog, group, "pads", NULL);
   size_t count = 0;
   for (int i = 0; i < n && i < 64; i++) {
      char key[24];
      g_snprintf(key, sizeof(key), "pad%d", i);
      gsize len = 0;
      gchar **v = g_key_file_get_string_list(catalog, group, key, &len, NULL);
      if (!v || len != 5 || strlen(v[0]) >= RR_COMPOUND_NAME_MAX ||
          strcmp(v[4], "pcm") || (strcmp(v[1], "in") && strcmp(v[1], "out")) ||
          (strcmp(v[2], "always") && strcmp(v[2], "request"))) {
         g_strfreev(v);
         continue;
      }
      const rr_audio_gst_pad_info_t info = {
         .name_template = v[0], .signal_type = 3,
         .output = !strcmp(v[1], "out"), .request = !strcmp(v[2], "request")
      };
      count++;
      bool more = !visit || visit(&info, user);
      g_strfreev(v);
      if (!more) {
         break;
      }
   }
   g_free(group);
   g_key_file_unref(catalog);
   return count;
}

/* GNU Radio Companion installs declarative *.block.yml inventories. This
 * native metadata scanner avoids requiring a Python runtime in rrserver.
 * The eventual GNU Radio worker must revalidate each block on its own host. */
typedef struct {
   rr_audio_gr_block_visit_fn visit;
   void *user;
   GHashTable *seen;
   size_t count;
   bool stopped;
} rr_gr_registry_scan_t;
static char *grc_yaml_top_field(const char *yaml,const char *key) {
   if(!yaml || !key) return NULL;
   gchar **lines=g_strsplit(yaml,"\n",-1);
   char *result=NULL;
   const size_t length=strlen(key);
   for(guint i=0;lines[i];i++) {
      const char *line=lines[i];
      if(strncmp(line,key,length) || line[length]!=':') continue;
      char *value=g_strdup(line+length+1);
      g_strstrip(value);
      size_t len=strlen(value);
      if(len>=2 && (value[0]=='"' || value[0]=='\'') &&
         value[len-1]==value[0]) {
         value[len-1]=0;
         memmove(value,value+1,len-1);
      }
      if (!*value) {
         g_free(value);
         continue;
      }
      result=value;
      break;
   }
   g_strfreev(lines);
   return result;
}
static bool grc_id_safe(const char *id) {
   if(!id || !*id || strlen(id)>=160) return false;
   for(const unsigned char *p=(const unsigned char *)id;*p;p++)
      if(!g_ascii_isalnum(*p) && *p!='_' && *p!='-') return false;
   return true;
}
static void grc_registry_walk(const char *dir,unsigned depth,
   rr_gr_registry_scan_t *scan) {
   if(!dir || !*dir || depth>3 || scan->stopped || scan->count>=4096) return;
   GDir *listing=g_dir_open(dir,0,NULL);
   if(!listing) return;
   const char *name;
   while((name=g_dir_read_name(listing)) && !scan->stopped &&
         scan->count<4096) {
      if(name[0]=='.') continue;
      char *path=g_build_filename(dir,name,NULL);
      if(depth<3 && g_file_test(path,G_FILE_TEST_IS_DIR)) {
         grc_registry_walk(path,depth+1,scan);
      } else if(g_str_has_suffix(name,".block.yml")) {
         GStatBuf statbuf;
         if(g_stat(path,&statbuf)==0 && statbuf.st_size>0 &&
            statbuf.st_size<=262144) {
            gchar *data=NULL;
            if(g_file_get_contents(path,&data,NULL,NULL)) {
               char *id=grc_yaml_top_field(data,"id");
               if(grc_id_safe(id) && !g_hash_table_contains(scan->seen,id)) {
                  char *label=grc_yaml_top_field(data,"label");
                  char *category=grc_yaml_top_field(data,"category");
                  const rr_audio_gr_block_info_t info={
                     .id=id,.label=label && *label?label:id,
                     .category=category && *category?category:"Other",
                     .filename=path};
                  g_hash_table_add(scan->seen,g_strdup(id));
                  scan->count++;
                  if(scan->visit && !scan->visit(&info,scan->user))
                     scan->stopped=true;
                  g_free(label);g_free(category);
               }
               g_free(id);
               g_free(data);
            }
         }
      }
      g_free(path);
   }
   g_dir_close(listing);
}
size_t rr_audio_gr_block_foreach(rr_audio_gr_block_visit_fn visit,void *user) {
   rr_gr_registry_scan_t scan={
      .visit=visit,.user=user,
      .seen=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL)};
   const char *override=g_getenv("GRC_BLOCKS_PATH");
   if(override && *override) {
      gchar **paths=g_strsplit(override,G_SEARCHPATH_SEPARATOR_S,-1);
      for(guint i=0;paths[i];i++) grc_registry_walk(paths[i],0,&scan);
      g_strfreev(paths);
   }
   /* GRC also discovers out-of-tree blocks in its per-user block
    * directory and in alternate installation prefixes. Keep the same
    * first-wins deduplication as the standard system inventories. */
   char *user_grc=g_build_filename(g_get_user_config_dir(),"gnuradio","grc","blocks",NULL);
   grc_registry_walk(user_grc,0,&scan);
   g_free(user_grc);
   char *legacy_grc=g_build_filename(g_get_home_dir(),".grc_gnuradio",NULL);
   grc_registry_walk(legacy_grc,0,&scan);
   g_free(legacy_grc);
   const char *const prefix_vars[]={"CONDA_PREFIX","VIRTUAL_ENV",NULL};
   for(guint i=0;prefix_vars[i] && !scan.stopped;i++) {
      const char *prefix=g_getenv(prefix_vars[i]);
      if(prefix && *prefix) {
         char *path=g_build_filename(prefix,"share","gnuradio","grc","blocks",NULL);
         grc_registry_walk(path,0,&scan);
         g_free(path);
      }
   }
   const char *const roots[]={
      g_get_user_data_dir(),"/usr/local/share","/usr/share",NULL
   };
   const char *const suffixes[]={"gnuradio/grc/blocks","grc/blocks",NULL};
   for(guint i=0;roots[i] && !scan.stopped;i++)
      for(guint j=0;suffixes[j] && !scan.stopped;j++) {
         char *path=g_build_filename(roots[i],suffixes[j],NULL);
         grc_registry_walk(path,0,&scan);
         g_free(path);
      }
   const gchar *const *system=g_get_system_data_dirs();
   for(guint i=0;system && system[i] && !scan.stopped;i++)
      for(guint j=0;suffixes[j] && !scan.stopped;j++) {
         char *path=g_build_filename(system[i],suffixes[j],NULL);
         grc_registry_walk(path,0,&scan);
         g_free(path);
      }
   g_hash_table_unref(scan.seen);
   return scan.count;
}

/* Extract only static, top-level GRC YAML stream port declarations.
 * Dynamic dtype/multiplicity expressions require a runtime descriptor,
 * not an invented connection. This scanner does not execute Python. */
typedef struct {
   char id[96], label[96], dtype[80], domain[40], multiplicity[40];
   bool active;
} rr_gr_port_staged_t;
static char *rr_gr_yaml_field(char *text) {
   char *value=strchr(text,':');
   if(!value) return NULL;
   value=g_strstrip(value+1);
   size_t length=strlen(value);
   if(length>=2 && (value[0]=='"' || value[0]=='\'') &&
      value[length-1]==value[0]) {
      value[length-1]=0;
      value++;
   }
   return value;
}
static bool rr_gr_port_emit(const rr_gr_port_staged_t *port,
   bool output,unsigned index,rr_audio_gr_port_visit_fn visit,void *user,
   size_t *total) {
   if(!port->active || *total>=64) return true;
   if(port->domain[0] && strcmp(port->domain,"stream")) return true;
   if(port->multiplicity[0] && strcmp(port->multiplicity,"1"))
      return true;
   uint32_t type=0;
   if(strstr(port->dtype,"complex") || !strcmp(port->dtype,"fc32") ||
      !strcmp(port->dtype,"cfloat")) type=7;
   else if(!strcmp(port->dtype,"float") || !strcmp(port->dtype,"real") ||
           !strcmp(port->dtype,"f32") || !strcmp(port->dtype,"double") ||
           !strcmp(port->dtype,"int") || !strcmp(port->dtype,"short") ||
           !strcmp(port->dtype,"byte")) type=8;
   if(!type) return true;
   char autogenerated[24];
   g_snprintf(autogenerated,sizeof(autogenerated),"%s%u",
      output?"out":"in",index);
   const char *id=grc_id_safe(port->id)?port->id:
      grc_id_safe(port->label)?port->label:autogenerated;
   const rr_audio_gr_port_info_t descriptor={
      .id=id,.signal_type=type,.output=output};
   ++*total;
   return !visit || visit(&descriptor,user);
}
size_t rr_audio_gr_port_foreach(const char *filename,
   rr_audio_gr_port_visit_fn visit,void *user) {
   if(!filename || !g_str_has_suffix(filename,".block.yml"))
      return 0;
   GStatBuf statbuf;
   if(g_stat(filename,&statbuf) || statbuf.st_size<=0 ||
      statbuf.st_size>262144) return 0;
   char *source=NULL;
   if(!g_file_get_contents(filename,&source,NULL,NULL)) return 0;
   gchar **lines=g_strsplit(source,"\n",-1);
   int section=0;
   unsigned input_index=0,output_index=0;
   rr_gr_port_staged_t current={0};
   size_t total=0;
   bool ongoing=true;
   for(guint i=0;lines[i] && ongoing;i++) {
      char *line=lines[i];
      if(!*line || *line=='#') continue;
      if(*line!=' ' && *line!='\t' && *line!='-') {
         if(section && current.active)
            ongoing=rr_gr_port_emit(&current,section==2,
               section==2?output_index++:input_index++,visit,user,&total);
         memset(&current,0,sizeof(current));
         section=!strncmp(line,"inputs:",7)?1:
                 !strncmp(line,"outputs:",8)?2:0;
         continue;
      }
      if(!section) continue;
      char *trimmed=g_strstrip(line);
      if(!*trimmed || *trimmed=='#') continue;
      if(*trimmed=='-') {
         if(current.active)
            ongoing=rr_gr_port_emit(&current,section==2,
               section==2?output_index++:input_index++,visit,user,&total);
         memset(&current,0,sizeof(current));
         current.active=true;
         trimmed=g_strstrip(trimmed+1);
      }
      char *value=rr_gr_yaml_field(trimmed);
      if(!value) continue;
      if(!strncmp(trimmed,"id:",3))
         g_strlcpy(current.id,value,sizeof(current.id));
      else if(!strncmp(trimmed,"label:",6))
         g_strlcpy(current.label,value,sizeof(current.label));
      else if(!strncmp(trimmed,"domain:",7))
         g_strlcpy(current.domain,value,sizeof(current.domain));
      else if(!strncmp(trimmed,"dtype:",6))
         g_strlcpy(current.dtype,value,sizeof(current.dtype));
      else if(!strncmp(trimmed,"multiplicity:",13))
         g_strlcpy(current.multiplicity,value,sizeof(current.multiplicity));
   }
   if(ongoing && section && current.active)
      rr_gr_port_emit(&current,section==2,
         section==2?output_index:input_index,visit,user,&total);
   g_strfreev(lines);
   g_free(source);
   return total;
}

/* Default state is safe even when a saved graph is missing a rig. */
static rr_audio_route_state_t disconnected_rig_state(void) {
   return (rr_audio_route_state_t){.remote_gain_percent = 100,
                                   .serial_gain_percent = 100,
                                   .modem_input_enabled = false,
                                   .ptt_control_enabled = true};
}
bool rr_audio_route_compile_matrix(const rr_audio_route_state_t *state, rr_audio_route_matrix_t *out) {
   if (!state || !out || state->remote_gain_percent > 200 || state->serial_gain_percent > 200) {
      return false;
   }
   /* Transport PCM OUT -> auxiliary processor -> transport PCM IN would
    * close a feedback path through external workers. Require an explicit
    * feedback/delay primitive before permitting this topology. */
   if (state->aux_to_transport && state->talkback_to_serial) {
      return false;
   }
   *out = (rr_audio_route_matrix_t){0};
   out->enabled[RR_AUDIO_ROUTE_SOURCE_CAPTURE][RR_AUDIO_ROUTE_SINK_TRANSPORT] = state->remote_rx;
   out->enabled[RR_AUDIO_ROUTE_SOURCE_CAPTURE][RR_AUDIO_ROUTE_SINK_AUX_PCM] = state->serial_rx;
   out->enabled[RR_AUDIO_ROUTE_SOURCE_CAPTURE][RR_AUDIO_ROUTE_SINK_PLAYBACK] = state->capture_monitor;
   out->enabled[RR_AUDIO_ROUTE_SOURCE_TRANSPORT][RR_AUDIO_ROUTE_SINK_TRANSPORT] = state->talkback_to_codec;
   out->enabled[RR_AUDIO_ROUTE_SOURCE_TRANSPORT][RR_AUDIO_ROUTE_SINK_AUX_PCM] = state->talkback_to_serial;
   out->enabled[RR_AUDIO_ROUTE_SOURCE_TRANSPORT][RR_AUDIO_ROUTE_SINK_PLAYBACK] = state->tx_playback;
   out->enabled[RR_AUDIO_ROUTE_SOURCE_AUX_PCM][RR_AUDIO_ROUTE_SINK_TRANSPORT] = state->aux_to_transport;
   out->enabled[RR_AUDIO_ROUTE_SOURCE_AUX_PCM][RR_AUDIO_ROUTE_SINK_PLAYBACK] = state->aux_to_playback;
   out->gain[RR_AUDIO_ROUTE_SINK_TRANSPORT] = state->remote_gain_percent;
   out->gain[RR_AUDIO_ROUTE_SINK_AUX_PCM] = state->serial_gain_percent;
   out->gain[RR_AUDIO_ROUTE_SINK_PLAYBACK] = 100;
   return true;
}
bool rr_audio_route_matrix_connected(const rr_audio_route_matrix_t *plan, rr_audio_route_source_t from, rr_audio_route_sink_t to) {
   return plan && (unsigned)from < RR_AUDIO_ROUTE_SOURCE_COUNT && (unsigned)to < RR_AUDIO_ROUTE_SINK_COUNT && plan->enabled[from][to];
}
/* The gain blocks have a single input/output each. Rig RX can fan out to
 * both; input pins cannot accept arbitrary producer identities yet. */
static const rr_audio_route_port_descriptor_t ports[] = {
   {"rig.rx", "rig-capture", "OUT", "PCM", RR_AUDIO_ROUTE_PORT_PCM, true, 2, 0, false, 0, 0, 0, false},
   {"gain.remote", "gain", "IN", "PCM", RR_AUDIO_ROUTE_PORT_PCM, false, 1, 0, false, 0, 0, 0, false},
   {"gain.remote", "gain", "OUT", "PCM", RR_AUDIO_ROUTE_PORT_PCM, true, 1, 0, false, 0, 0, 0, false},
   {"gain.remote", "gain", "GAIN", "percent", RR_AUDIO_ROUTE_PORT_NUMBER, false, 1, 0, true, 0, 200, 0, true},
   {"gain.serial", "gain", "IN", "PCM", RR_AUDIO_ROUTE_PORT_PCM, false, 1, 0, false, 0, 0, 0, false},
   {"gain.serial", "gain", "OUT", "PCM", RR_AUDIO_ROUTE_PORT_PCM, true, 1, 0, false, 0, 0, 0, false},
   {"gain.serial", "gain", "GAIN", "percent", RR_AUDIO_ROUTE_PORT_NUMBER, false, 1, 0, true, 0, 200, 0, true},
   {"remote.rx", "encoder-output", "IN", "PCM", RR_AUDIO_ROUTE_PORT_PCM, false, 1, 0, false, 0, 0, 0, false},
   {"serial.rx", "decoder-input", "IN", "PCM", RR_AUDIO_ROUTE_PORT_PCM, false, 1, 0, false, 0, 0, 0, false}};
/* Rig descriptors are shared by server, client and future script bindings.
 * No server hardware state, PTT authority or GUI linkage is stored here. */
/* The fwdsp codec manager already owns negotiation and per-channel fan-out.
 * These endpoint pins are an inventory/control-plane view of that existing
 * execution path, not a second codec graph or a physical sound device. */
bool rr_audio_route_transport_id(const char *rig_uuid, char *out, size_t capacity) {
   if (!rig_uuid || !*rig_uuid || !out || !capacity || strchr(rig_uuid, '.')) {
      return false;
   }
   int n = g_snprintf(out, capacity, "%s.transport", rig_uuid);
   return n > 0 && (size_t)n < capacity;
}
bool rr_audio_route_pcm_endpoint_port(const char *block_id, unsigned sample_rate_hz, bool output, rr_audio_route_port_descriptor_t *out) {
   if (!block_id || !*block_id || !out || (sample_rate_hz != 16000 && sample_rate_hz != 44100 && sample_rate_hz != 48000)) {
      return false;
   }
   *out = (rr_audio_route_port_descriptor_t){.block_id = block_id,
                                             .kind = "audio-endpoint",
                                             .pin_id = output ? "PCM_OUT" : "PCM_IN",
                                             .unit = "PCM",
                                             .signal = RR_AUDIO_ROUTE_PORT_PCM,
                                             .output = output,
                                             .multiplicity = output ? RR_AUDIO_ROUTE_FANOUT_UNLIMITED : 1u,
                                             .rate_hz = sample_rate_hz};
   return true;
}
unsigned rr_audio_route_transport_pin_count(unsigned channels) {
   return channels == 1 || channels == 2 ? channels : 0;
}
bool rr_audio_route_transport_port_format_at(const char *block_id,
                                              bool output, unsigned rate_hz,
                                              unsigned channels, unsigned lane,
                                              rr_audio_route_port_descriptor_t *out) {
   if (!block_id || !*block_id || !out ||
       (rate_hz != 16000 && rate_hz != 44100 && rate_hz != 48000) ||
       !rr_audio_route_transport_pin_count(channels) || lane >= channels)
      return false;
   if (!rr_audio_route_pcm_endpoint_port(block_id, rate_hz, output, out))
      return false;
   out->kind = "fwdsp-transport";
   out->pin_id = lane ? (output ? "R_OUT" : "R_IN")
                      : (output ? "L_OUT" : "L_IN");
   out->unit = "PCM mono";
   return true;
}
bool rr_audio_route_transport_port_at(const char *block_id, bool output, rr_audio_route_port_descriptor_t *out) {
   return rr_audio_route_transport_port_format_at(block_id, output,
                                                  16000, 1, 0, out);
}
bool rr_audio_route_codec_id(const char *rig_uuid, bool encode, char *out, size_t capacity) {
   if (!rig_uuid || !*rig_uuid || !out || !capacity || strchr(rig_uuid, '.')) {
      return false;
   }
   int n = g_snprintf(out, capacity, "%s.%s.codec", rig_uuid, encode ? "tx" : "rx");
   return n > 0 && (size_t)n < capacity;
}
bool rr_audio_route_codec_port_at(const char *block_id, bool encode, rr_audio_route_port_descriptor_t *out) {
   if (!block_id || !*block_id || !out) {
      return false;
   }
   *out = (rr_audio_route_port_descriptor_t){.block_id = block_id,
                                             .kind = encode ? "codec-encoder-fanout" : "codec-decoder-fanin",
                                             .pin_id = encode ? "PCM_IN" : "PCM_OUT",
                                             .unit = "PCM",
                                             .signal = RR_AUDIO_ROUTE_PORT_PCM,
                                             .output = !encode,
                                             .multiplicity = encode ? 1u : RR_AUDIO_ROUTE_FANOUT_UNLIMITED,
                                             .rate_hz = 16000};
   return true;
}
bool rr_audio_route_device_id(const char *rig_uuid, bool capture, char *out, size_t capacity) {
   if (!rig_uuid || !*rig_uuid || !out || !capacity || strchr(rig_uuid, '.')) {
      return false;
   }
   int written = g_snprintf(out, capacity, "device.%s.%s", rig_uuid, capture ? "capture" : "playback");
   return written > 0 && (size_t)written < capacity;
}
bool rr_audio_route_device_port_at(const char *block_id, bool capture, unsigned rate_hz, rr_audio_route_port_descriptor_t *out) {
   if (!block_id || !*block_id || !out || (rate_hz && rate_hz != 44100 && rate_hz != 48000)) {
      return false;
   }
   *out = (rr_audio_route_port_descriptor_t){.block_id = block_id,
                                             .kind = capture ? "audio-device-capture" : "audio-device-playback",
                                             .pin_id = capture ? "PCM_OUT" : "PCM_IN",
                                             .unit = "PCM",
                                             .signal = RR_AUDIO_ROUTE_PORT_PCM,
                                             .output = capture,
                                             .multiplicity = capture ? RR_AUDIO_ROUTE_FANOUT_UNLIMITED : 1u,
                                             .rate_hz = rate_hz};
   return true;
}
unsigned rr_audio_route_rig_control_port_count(void) {
   return 7u;
}
unsigned rr_audio_route_rig_port_count(bool has_rx, bool has_tx) {
   return 7u + (has_rx ? 2u : 0u) + (has_tx ? 2u : 0u);
}
bool rr_audio_route_rig_port_at_rate(const char *rig_id, unsigned index, bool has_rx, bool has_tx, unsigned hq_rate, rr_audio_route_port_descriptor_t *out) {
   if (!rig_id || !*rig_id || !out) {
      return false;
   }
   static const rr_audio_route_port_descriptor_t capability[] = {
      {NULL, "rig", "PTT", "bool", RR_AUDIO_ROUTE_PORT_BOOLEAN, false, 1, 0, true, 0, 1, 0, false},
      {NULL, "rig", "COS", "bool", RR_AUDIO_ROUTE_PORT_BOOLEAN, true, 1, 0, true, 0, 1, 0, false},
      {NULL, "rig", "FREQ", "Hz", RR_AUDIO_ROUTE_PORT_NUMBER, false, 1, 0, true, 0, 6000000000., 0, false},
      {NULL, "rig", "MODE", "mode", RR_AUDIO_ROUTE_PORT_NUMBER, false, 1, 0, false, 0, 0, 0, false},
      /* Unlike FREQ (input to rig control), VFO_OUT observes the
       * receiver's tuned frequency and can drive independent SDR slices.
       * An output cable never grants authority to retune the source rig. */
      {NULL, "rig", "VFO_OUT", "Hz", RR_AUDIO_ROUTE_PORT_NUMBER, true, 1, 0, true, 0, 6000000000., 0, false},
      /* Read-only mode observation. It cannot write to the source rig. */
      {NULL, "rig", "MODE_OUT", "mode", RR_AUDIO_ROUTE_PORT_NUMBER, true, 1, 0, false, 0, 0, 0, false},
      {NULL, "rig", "KEY", "bool", RR_AUDIO_ROUTE_PORT_BOOLEAN, false, 1, 0, true, 0, 1, 0, false},
      {NULL, "rig", "RX_PCM", "PCM", RR_AUDIO_ROUTE_PORT_PCM, true, 1, 16000, false, 0, 0, 0, false},
      {NULL, "rig", "RX_HQ", "PCM", RR_AUDIO_ROUTE_PORT_PCM, true, 1, 0, false, 0, 0, 0, false},
      {NULL, "rig", "TX_PCM", "PCM", RR_AUDIO_ROUTE_PORT_PCM, false, 1, 16000, false, 0, 0, 0, false},
      {NULL, "rig", "TX_HQ", "PCM", RR_AUDIO_ROUTE_PORT_PCM, false, 1, 0, false, 0, 0, 0, false}};
   unsigned pick = index;
   if (index >= 7) {
      if (has_rx && index < 9) {
         pick = index;
      } else if (has_tx && index >= 7 + (has_rx ? 2u : 0u) && index < 9 + (has_rx ? 2u : 0u)) {
         pick = 9 + index - (7 + (has_rx ? 2u : 0u));
      } else {
         return false;
      }
   }
   if (pick >= G_N_ELEMENTS(capability)) {
      return false;
   }
   *out = capability[pick];
   if (pick == 8 || pick == 10) {
      if (hq_rate && hq_rate != 44100 && hq_rate != 48000) {
         return false;
      }
      out->rate_hz = hq_rate;
   }
   out->block_id = rig_id;
   return true;
}
bool rr_audio_route_rig_port_at(const char *rig_id, unsigned index, bool has_rx, bool has_tx, rr_audio_route_port_descriptor_t *out) {
   return rr_audio_route_rig_port_at_rate(rig_id, index, has_rx, has_tx, 0, out);
}
bool rr_audio_route_topology(const rr_audio_route_state_t *state, rr_audio_route_topology_t *out) {
   if (!state || !out || state->remote_gain_percent > 200 || state->serial_gain_percent > 200) {
      return false;
   }
   *out = (rr_audio_route_topology_t){.node_count = RR_AUDIO_ROUTE_MAX_NODES,
                                      .nodes = {{"rig.rx", "Rig RX capture", "rig-capture", true, false, 100},
                                                {"gain.remote", "Remote RX gain", "gain", false, false, state->remote_gain_percent},
                                                {"remote.rx", "Remote RX encoder", "encoder-output", false, true, 100},
                                                {"gain.serial", "Serial RX gain", "gain", false, false, state->serial_gain_percent},
                                                {"serial.rx", "Serial RX decoder", "decoder-input", false, true, 100}}};
   if (state->remote_rx) {
      out->edges[out->edge_count++] = (rr_audio_route_edge_t){0, 1};
      out->edges[out->edge_count++] = (rr_audio_route_edge_t){1, 2};
   }
   if (state->serial_rx) {
      out->edges[out->edge_count++] = (rr_audio_route_edge_t){0, 3};
      out->edges[out->edge_count++] = (rr_audio_route_edge_t){3, 4};
   }
   return true;
}
/* Compile executable RX sink paths from the same topology the
 * editor renders and rr_audio_graph validates. The first execution stage
 * supports an optional gain processor between rig RX and each sink. */
bool rr_audio_route_compile_execution(const rr_audio_route_state_t *state, rr_audio_route_execution_t *out) {
   if (!state || !out) {
      return false;
   }
   rr_audio_route_topology_t graph;
   if (!rr_audio_route_topology(state, &graph)) {
      return false;
   }
   rr_audio_route_execution_t result = {0};
   const char *sinks[] = {"remote.rx", "serial.rx"};
   for (unsigned sink = 0; sink < G_N_ELEMENTS(sinks); sink++) {
      unsigned sink_index = graph.node_count;
      for (unsigned i = 0; i < graph.node_count; i++) {
         if (!strcmp(graph.nodes[i].id, sinks[sink])) {
            sink_index = i;
            break;
         }
      }
      if (sink_index == graph.node_count) {
         return false;
      }
      for (unsigned e = 0; e < graph.edge_count; e++) {
         if (graph.edges[e].dst != sink_index) {
            continue;
         }
         unsigned gain_index = graph.edges[e].src;
         if (gain_index >= graph.node_count || strcmp(graph.nodes[gain_index].kind, "gain")) {
            return false;
         }
         bool fed = false;
         for (unsigned j = 0; j < graph.edge_count; j++) {
            if (graph.edges[j].src == 0 && graph.edges[j].dst == gain_index) {
               fed = true;
               break;
            }
         }
         if (!fed) {
            return false;
         }
         if (sink == 0) {
            result.remote_rx = true;
            result.remote_gain_percent = graph.nodes[gain_index].gain_percent;
         } else {
            result.serial_rx = true;
            result.serial_gain_percent = graph.nodes[gain_index].gain_percent;
         }
      }
   }
   /* Preserve gain settings on disconnected branches for later reconnection. */
   if (!result.remote_rx) {
      result.remote_gain_percent = state->remote_gain_percent;
   }
   if (!result.serial_rx) {
      result.serial_gain_percent = state->serial_gain_percent;
   }
   *out = result;
   return true;
}
rr_audio_graph_t *rr_audio_route_fabric_create_rate(const rr_audio_route_state_t *state, unsigned hq_rate) {
   rr_audio_route_matrix_t routes;
   if (!rr_audio_route_compile_matrix(state, &routes) || (hq_rate != 44100 && hq_rate != 48000)) {
      return NULL;
   }
   /* Native HQ capture never needs a 16->HQ->16 loop. Transport
    * and auxiliary processors each expose independent PCM input/output
    * endpoints; no signal is implicitly fed back through a processor.
    * The auxiliary output is a normal 16k source, initially disconnected,
    * until a producer is explicitly routed and authorized. */
   typedef struct {
      const char *name;
      rr_ag_node_type_t type;
      unsigned input, output;
   } node_def_t;
   const node_def_t nodes[] = {{"capture.hq", RR_AG_SOURCE, 0, hq_rate},       {"capture.lq", RR_AG_SOURCE, 0, 16000},
                               {"transport.pcm.out", RR_AG_SOURCE, 0, 16000},  {"capture.src.lq", RR_AG_PROCESSOR, hq_rate, 16000},
                               {"playback.mix.lq", RR_AG_MIXER, 16000, 16000}, {"playback.src.hq", RR_AG_PROCESSOR, 16000, hq_rate},
                               {"transport.pcm.in", RR_AG_SINK, 16000, 0},     {"aux.pcm.in", RR_AG_SINK, 16000, 0},
                               {"aux.pcm.out", RR_AG_SOURCE, 0, 16000},        {"playback.pcm.in", RR_AG_SINK, hq_rate, 0}};
   rr_audio_graph_t *graph = rr_audio_graph_new();
   if (!graph) {
      return NULL;
   }
   bool valid = true;
   for (unsigned i = 0; i < G_N_ELEMENTS(nodes) && valid; i++) {
      valid =
         rr_audio_graph_add_node(graph, nodes[i].name, nodes[i].type) && rr_audio_graph_set_pcm_rates(graph, nodes[i].name, nodes[i].input, nodes[i].output);
      if (valid && nodes[i].type == RR_AG_SINK) {
         valid = rr_audio_graph_set_input_policy(graph, nodes[i].name, RR_AG_INPUT_MIX);
      }
   }
#define ROUTE_EDGE(src, dst)                                                                                                                                   \
   do {                                                                                                                                                        \
      if (valid) {                                                                                                                                             \
         valid = rr_audio_graph_add_link(graph, (src), (dst), RR_AG_NORMAL);                                                                                   \
      }                                                                                                                                                        \
   } while (0)
   if (valid && state->capture_to_rx) {
      /* No path through both converters: native HQ reaches PCM sinks only
       * through capture.src.lq and never reaches playback.src.hq. */
      if (state->remote_rx || state->serial_rx) {
         ROUTE_EDGE("capture.hq", "capture.src.lq");
      }
      if (state->remote_rx) {
         ROUTE_EDGE("capture.src.lq", "transport.pcm.in");
         ROUTE_EDGE("capture.lq", "transport.pcm.in");
      }
      if (state->serial_rx) {
         ROUTE_EDGE("capture.src.lq", "aux.pcm.in");
         ROUTE_EDGE("capture.lq", "aux.pcm.in");
      }
      if (state->capture_monitor) {
         ROUTE_EDGE("capture.hq", "playback.pcm.in");
         ROUTE_EDGE("capture.lq", "playback.mix.lq");
      }
   }
   if (routes.enabled[RR_AUDIO_ROUTE_SOURCE_TRANSPORT][RR_AUDIO_ROUTE_SINK_TRANSPORT]) {
      ROUTE_EDGE("transport.pcm.out", "transport.pcm.in");
   }
   if (routes.enabled[RR_AUDIO_ROUTE_SOURCE_AUX_PCM][RR_AUDIO_ROUTE_SINK_TRANSPORT]) {
      ROUTE_EDGE("aux.pcm.out", "transport.pcm.in");
   }
   if (routes.enabled[RR_AUDIO_ROUTE_SOURCE_AUX_PCM][RR_AUDIO_ROUTE_SINK_PLAYBACK]) {
      ROUTE_EDGE("aux.pcm.out", "playback.mix.lq");
   }
   if (routes.enabled[RR_AUDIO_ROUTE_SOURCE_TRANSPORT][RR_AUDIO_ROUTE_SINK_AUX_PCM]) {
      ROUTE_EDGE("transport.pcm.out", "aux.pcm.in");
   }
   if (routes.enabled[RR_AUDIO_ROUTE_SOURCE_TRANSPORT][RR_AUDIO_ROUTE_SINK_PLAYBACK]) {
      ROUTE_EDGE("transport.pcm.out", "playback.mix.lq");
   }
   if (valid && ((state->capture_to_rx && state->capture_monitor) || state->tx_playback || state->aux_to_playback)) {
      ROUTE_EDGE("playback.mix.lq", "playback.src.hq");
      ROUTE_EDGE("playback.src.hq", "playback.pcm.in");
   }
#undef ROUTE_EDGE
   if (!valid) {
      rr_audio_graph_free(graph);
      return NULL;
   }
   return graph;
}
rr_audio_graph_t *rr_audio_route_fabric_create(const rr_audio_route_state_t *state) {
   return rr_audio_route_fabric_create_rate(state, 48000);
}
/* Shared headless topology for the entire server document. A separate
 * fabric is only a temporary validated template; it is copied into one
 * host graph with stable rig UUID namespaces before it is destroyed.
 * Pages and trunk presentation never alter the PCM executor topology. */
rr_audio_graph_t *rr_audio_route_document_pcm_graph(const rr_audio_route_document_t *doc, unsigned hq_rate) {
   if (!doc || doc->rig_count > RR_AUDIO_ROUTE_MAX_RIGS ||
       (hq_rate != 44100 && hq_rate != 48000))
      return NULL;
   rr_audio_graph_t *combined = rr_audio_graph_new();
   if (!combined)
      return NULL;
   rr_audio_graph_snapshot_t *template = g_new0(rr_audio_graph_snapshot_t, 1);
   bool ok = template != NULL;
   for (unsigned i = 0; ok && i < doc->rig_count; i++) {
      const rr_audio_route_rig_t *rig = &doc->rigs[i];
      /* The executor graph must agree with the user-visible patchbay:
       * no rig-owned capture/playback route exists without an explicit
       * physical-card connection. Old per-rig flags cannot synthesize one. */
      rr_audio_route_state_t state = rig->state;
      state.capture_to_rx = false;
      state.playback_to_device = false;
      for (unsigned e = 0; e < doc->capture_edge_count; e++)
         if (!g_ascii_strcasecmp(doc->capture_edges[e].rig_uuid, rig->uuid))
            state.capture_to_rx = true;
      /* TCI is another explicit backend media producer; only its
       * committed L/R cable permits capture on this rig. */
      if(rr_audio_route_document_tci_rx_channel(doc,rig->uuid,0) ||
         rr_audio_route_document_tci_rx_channel(doc,rig->uuid,1))
         state.capture_to_rx = true;
      for (unsigned e = 0; e < doc->sink_edge_count; e++)
         if (!g_ascii_strcasecmp(doc->sink_edges[e].rig_uuid, rig->uuid))
            state.playback_to_device = true;
      rr_audio_graph_t *part = rr_audio_route_fabric_create_rate(&state, hq_rate);
      ok = part && rr_audio_graph_snapshot(part, template) &&
           rr_audio_graph_append_pcm_snapshot(combined, template, rig->uuid);
      rr_audio_graph_free(part);
   }
   g_free(template);
   if (!ok) {
      rr_audio_graph_free(combined);
      return NULL;
   }
   return combined;
}
rr_audio_graph_t *rr_audio_route_graph_create(const rr_audio_route_state_t *state) {
   rr_audio_route_topology_t topology;
   if (!rr_audio_route_topology(state, &topology)) {
      return NULL;
   }
   rr_audio_graph_t *graph = rr_audio_graph_new();
   if (!graph) {
      return NULL;
   }
   for (unsigned i = 0; i < topology.node_count; i++) {
      rr_ag_node_type_t type = topology.nodes[i].source ? RR_AG_SOURCE : topology.nodes[i].sink ? RR_AG_SINK : RR_AG_PROCESSOR;
      if (!rr_audio_graph_add_node(graph, topology.nodes[i].id, type) ||
          !rr_audio_graph_set_pcm_rates(graph, topology.nodes[i].id, type == RR_AG_SOURCE ? 0u : 16000u, type == RR_AG_SINK ? 0u : 16000u)) {
         rr_audio_graph_free(graph);
         return NULL;
      }
   }
   for (unsigned i = 0; i < topology.edge_count; i++) {
      const rr_audio_route_edge_t *edge = &topology.edges[i];
      if (edge->src >= topology.node_count || edge->dst >= topology.node_count ||
          !rr_audio_graph_add_channel_link(graph, topology.nodes[edge->src].id, topology.nodes[edge->dst].id, RR_AG_NORMAL, RR_AG_CHANNEL_LEFT)) {
         rr_audio_graph_free(graph);
         return NULL;
      }
   }
   return graph;
}
unsigned rr_audio_route_port_count(void) {
   return (unsigned)G_N_ELEMENTS(ports);
}
bool rr_audio_route_port_at(unsigned index, const rr_audio_route_state_t *state, rr_audio_route_port_descriptor_t *out) {
   if (!state || !out || index >= G_N_ELEMENTS(ports)) {
      return false;
   }
   *out = ports[index];
   if (!strcmp(out->block_id, "gain.remote") && !strcmp(out->pin_id, "GAIN")) {
      out->current = state->remote_gain_percent;
   } else if (!strcmp(out->block_id, "gain.serial") && !strcmp(out->pin_id, "GAIN")) {
      out->current = state->serial_gain_percent;
   }
   return true;
}
static const char initial[] = "[audio-routing]\n"
                              "version=7\n"
                              "rig_rx_remote_rx=false\n"
                              "rig_rx_serial_rx=false\n"
                              "capture_to_rx=false\n"
                              "tx_playback=false\n"
                              "playback_to_device=false\n"
                              "modem_input_enabled=false\n"
                              "ptt_control_enabled=true\n"
                              "talkback_to_codec=false\n"
                              "talkback_to_serial=false\n"
                              "capture_monitor=false\n"
                              "aux_to_transport=false\n"
                              "aux_to_playback=false\n"
                              "remote_gain_percent=100\n"
                              "serial_gain_percent=100\n";

const char *rr_audio_route_default(void) {
   return initial;
}

/* Identical device-list semantics for GTK client and headless server.
 * Only identifiers are collected here: no endpoint is opened by selection.
 * Each direction owns its own namespace; duplicate names are collapsed. */
GPtrArray *rr_audio_route_devices_collect(const char *captures, const char *playbacks, const char *primary_capture, const char *primary_playback) {
   GPtrArray *items = g_ptr_array_new_with_free_func(g_free);
   GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
   const char *lists[] = {captures, playbacks};
   const char *primary[] = {primary_capture, primary_playback};
   for (guint direction = 0; direction < G_N_ELEMENTS(lists); direction++) {
      if (!lists[direction] || !*lists[direction]) {
         continue;
      }
      gchar **names = g_strsplit(lists[direction], ";", -1);
      for (guint i = 0; names[i]; i++) {
         gchar *name = g_strstrip(names[i]);
         if (!*name || !strcmp(name, "none") || (!direction && !strcmp(name, "default")) || (direction && g_str_has_prefix(name, "src."))) {
            continue;
         }
         if (!g_utf8_validate(name, -1, NULL) || strlen(name) > 255) {
            continue;
         }
         gchar *key = g_strdup_printf("%u:%s", direction, name);
         if (g_hash_table_contains(seen, key)) {
            g_free(key);
            continue;
         }
         g_hash_table_add(seen, key);
         rr_audio_route_device_selection_t *ep = g_malloc0(sizeof(*ep) + strlen(name) + 1);
         ep->name = (char *)(ep + 1);
         memcpy(ep->name, name, strlen(name) + 1);
         ep->capture = direction == 0;
         ep->primary = primary[direction] && !strcmp(primary[direction], name);
         g_ptr_array_add(items, ep);
      }
      g_strfreev(names);
   }
   g_hash_table_unref(seen);
   return items;
}
char *rr_audio_route_card_profile_key(const char *card_name) {
   if (!card_name || !*card_name) {
      return NULL;
   }
   char *digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, card_name, -1);
   if (!digest) {
      return NULL;
   }
   char *key = g_strdup_printf("audio.card-profile.%.24s", digest);
   g_free(digest);
   return key;
}
static bool document_uuid_valid(const char *uuid) {
   if (!uuid || strlen(uuid) != 36) {
      return false;
   }
   for (unsigned i = 0; i < 36; i++) {
      if (i == 8 || i == 13 || i == 18 || i == 23) {
         if (uuid[i] != '-') {
            return false;
         }
      } else if (!g_ascii_isxdigit(uuid[i])) {
         return false;
      }
   }
   return true;
}
static const char *const tone_bus_names[] = {
   "rx.lq", "rx.hq", "network.lq", "aux.lq", "tx.hq"
};
const char *rr_audio_tone_bus_name(rr_audio_tone_bus_t bus) {
   return (unsigned)bus < G_N_ELEMENTS(tone_bus_names) ? tone_bus_names[bus] : NULL;
}
bool rr_audio_tone_bus_parse(const char *name, rr_audio_tone_bus_t *bus) {
   if (!name || !bus) {
      return false;
   }
   for (unsigned i = 0; i < G_N_ELEMENTS(tone_bus_names); i++) {
      if (!strcmp(name, tone_bus_names[i])) {
         *bus = (rr_audio_tone_bus_t)i;
         return true;
      }
   }
   return false;
}
bool rr_audio_route_key_source_valid(const rr_audio_route_document_t *doc, const char *source) {
   if (!doc || !source || doc->tone_count > RR_AUDIO_ROUTE_MAX_TONES) {
      return false;
   }
   if (!*source) {
      return true;
   }
   if (!g_str_has_prefix(source, "tone.")) {
      return false;
   }
   for (unsigned i = 0; i < doc->tone_count; i++) {
      if (!strcmp(source + 5, doc->tones[i].id)) {
         return true;
      }
   }
   return false;
}
bool rr_audio_route_tone_remove(rr_audio_route_document_t *doc, unsigned index) {
   if (!doc || index >= doc->tone_count || doc->tone_count > RR_AUDIO_ROUTE_MAX_TONES) {
      return false;
   }
   char id[80];
   g_snprintf(id, sizeof(id), "tone.%s", doc->tones[index].id);
   for (unsigned i = 0; i < doc->rig_count; i++) {
      if (!strcmp(doc->rigs[i].key_source, id)) {
         doc->rigs[i].key_source[0] = 0;
      }
   }
   for (unsigned i = 0; i < doc->page_block_count; i++) {
      if (!strcmp(doc->page_blocks[i].block_id, id)) {
         memmove(&doc->page_blocks[i], &doc->page_blocks[i + 1],
                 (--doc->page_block_count - i) * sizeof(doc->page_blocks[0]));
         break;
      }
   }
   memmove(&doc->tones[index], &doc->tones[index + 1],
           (--doc->tone_count - index) * sizeof(doc->tones[0]));
   return true;
}
bool rr_audio_route_tone_valid(const rr_audio_route_tone_t *tone) {
   if (!tone || !memchr(tone->id, 0, sizeof(tone->id)) ||
       !memchr(tone->source_rig, 0, sizeof(tone->source_rig)) ||
       !tone->id[0] || (tone->source_rig[0] && !document_uuid_valid(tone->source_rig))) {
      return false;
   }
   for (const unsigned char *p = (const unsigned char *)tone->id; *p; p++) {
      if (!g_ascii_isalnum(*p) && *p != '_' && *p != '-') {
         return false;
      }
   }
   return rr_audio_tone_bus_name(tone->source_bus) &&
          isfinite(tone->x) && isfinite(tone->y) && tone->x >= 0. && tone->y >= 0. &&
          tone->x <= 100000. && tone->y <= 100000. &&
          tone->frequency_hz >= 100.f && tone->frequency_hz <= 7000.f &&
          rr_audio_tone_detector_config_valid(16000, tone->frequency_hz, tone->tolerance_hz, tone->threshold_dbfs, tone->purity) &&
          rr_audio_tone_detector_config_valid(44100, tone->frequency_hz, tone->tolerance_hz, tone->threshold_dbfs, tone->purity) &&
          rr_audio_tone_detector_config_valid(48000, tone->frequency_hz, tone->tolerance_hz, tone->threshold_dbfs, tone->purity);
}
/* Native switch slots are stable graph identities. A selection changes which
 * existing cable receives PCM; it never creates or removes a cable. */
bool rr_audio_route_switch_config(const rr_audio_route_addon_t *node,
                                  char *direction, unsigned *rate,
                                  unsigned *selected) {
   if (!node || strcmp(node->plugin_id, RR_AUDIO_ROUTE_SWITCH_PLUGIN)) {
      return false;
   }
   char d = 0, tail = 0;
   unsigned r = 0, slot = 0;
   if (sscanf(node->state, "%c:%u:%u%c", &d, &r, &slot, &tail) != 3 ||
       (d != 'I' && d != 'O') ||
       (r != 16000 && r != 44100 && r != 48000) ||
       slot > RR_AUDIO_ROUTE_SWITCH_CHANNELS) {
      return false;
   }
   if (direction) *direction = d;
   if (rate) *rate = r;
   if (selected) *selected = slot;
   return true;
}
bool rr_audio_route_switch_select(rr_audio_route_addon_t *node,
                                  unsigned selected) {
   char direction = 0;
   unsigned rate = 0;
   if (!rr_audio_route_switch_config(node, &direction, &rate, NULL) ||
       selected > RR_AUDIO_ROUTE_SWITCH_CHANNELS) {
      return false;
   }
   g_snprintf(node->state, sizeof(node->state), "%c:%u:%u",
              direction, rate, selected);
   return true;
}
bool rr_audio_route_switch_pin(const rr_audio_route_addon_t *node,
                               const char *pin, bool output,
                               unsigned *rate, bool *control) {
   char direction = 0;
   unsigned hz = 0;
   if (!pin || !rr_audio_route_switch_config(node, &direction, &hz, NULL)) {
      return false;
   }
   bool cv = !output && !strcmp(pin, "SELECT");
   bool pcm = false;
   if (direction == 'O') {
      if (!output) {
         pcm = !strcmp(pin, "IN");
      } else {
         unsigned number = 0;
         char extra = 0;
         pcm = sscanf(pin, "OUT%u%c", &number, &extra) == 1 &&
               number >= 1 && number <= RR_AUDIO_ROUTE_SWITCH_CHANNELS;
      }
   } else if (output) {
      pcm = !strcmp(pin, "OUT");
   } else {
      unsigned number = 0;
      char extra = 0;
      pcm = sscanf(pin, "IN%u%c", &number, &extra) == 1 &&
            number >= 1 && number <= RR_AUDIO_ROUTE_SWITCH_CHANNELS;
   }
   if (!pcm && !cv) return false;
   if (rate) *rate = cv ? 0 : hz;
   if (control) *control = cv;
   return true;
}
static const rr_audio_route_addon_t *document_switch(
   const rr_audio_route_document_t *doc, const char *id) {
   for (unsigned i = 0; doc && id && i < doc->addon_count; i++) {
      if (!strcmp(doc->addons[i].id, id) &&
          rr_audio_route_switch_config(&doc->addons[i], NULL, NULL, NULL)) {
         return &doc->addons[i];
      }
   }
   return NULL;
}
/* Unknown add-on types may be stored, but never gain execution authority
 * from a snapshot. Validation is deliberately independent of loaded modules. */
bool rr_audio_route_slew_config(const rr_audio_route_addon_t *node,
                                 double *rise_ms,double *fall_ms) {
   if(!node || strcmp(node->plugin_id,RR_AUDIO_ROUTE_SLEW_PLUGIN))
      return false;
   const char *value=node->state;
   char *end=NULL;
   if(!value[0])return false;
   double rise=g_ascii_strtod(value,&end);
   if(end==value || *end!='|')return false;
   value=end+1;
   double fall=g_ascii_strtod(value,&end);
   if(end==value || *end || !isfinite(rise) || !isfinite(fall) ||
      rise<0. || fall<0. || rise>86400000. || fall>86400000.)
      return false;
   if(rise_ms)*rise_ms=rise;
   if(fall_ms)*fall_ms=fall;
   return true;
}
bool rr_audio_route_cv_pin(const rr_audio_route_addon_t *node,
                            const char *pin,bool output,
                            uint32_t *signal,uint32_t *rate) {
   if(!node || !pin)return false;
   if(!strcmp(node->plugin_id,RR_AUDIO_ROUTE_SLEW_PLUGIN)) {
      if(!rr_audio_route_slew_config(node,NULL,NULL) ||
         strcmp(pin,output?"CV OUT":"CV IN"))return false;
   } else if(!strcmp(node->plugin_id,RR_AUDIO_ROUTE_CV_SOURCE_PLUGIN)) {
      if(!output || strcmp(pin,"CV OUT") || node->state[0])return false;
   } else return false;
   if(signal)*signal=RR_SIGNAL_NUMBER;
   if(rate)*rate=0;
   return true;
}
static bool document_addon_valid(const rr_audio_route_addon_t *node) {
   if (!node || !node->id[0] || !node->plugin_id[0] ||
       !memchr(node->id, 0, sizeof(node->id)) ||
       !memchr(node->plugin_id, 0, sizeof(node->plugin_id)) ||
       !memchr(node->state, 0, sizeof(node->state)) ||
       !memchr(node->label, 0, sizeof(node->label)) ||
       !g_utf8_validate(node->label,-1,NULL) ||
       !isfinite(node->x) || !isfinite(node->y) ||
       !g_utf8_validate(node->state,-1,NULL)) return false;
   if (!strcmp(node->plugin_id, RR_AUDIO_ROUTE_SWITCH_PLUGIN) &&
       !rr_audio_route_switch_config(node, NULL, NULL, NULL)) return false;
   if (!strcmp(node->plugin_id,RR_AUDIO_ROUTE_SLEW_PLUGIN) &&
       !rr_audio_route_slew_config(node,NULL,NULL))return false;
   if (!strcmp(node->plugin_id,RR_AUDIO_ROUTE_CV_SOURCE_PLUGIN) &&
       node->state[0])return false;
   if ((!strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_IN_PLUGIN) ||
        !strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_OUT_PLUGIN) ||
        !strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN)) &&
       !rr_audio_route_message_trunk_config(node,NULL,NULL)) return false;
   if ((!strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SOURCE_PLUGIN) ||
        !strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SINK_PLUGIN)) &&
       !rr_audio_route_message_local_pin(node,
         !strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SOURCE_PLUGIN)?
           "MESSAGE OUT":"MESSAGE IN",
         !strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SOURCE_PLUGIN),
         NULL,NULL)) return false;
   if ((!strcmp(node->plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN) ||
        !strcmp(node->plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN)) &&
       !rr_audio_route_rpc_pin(node,
         !strcmp(node->plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN)?
            "REQUEST OUT":"REPLY OUT",true,NULL,NULL)) return false;
   bool segment_start=true;
   for (const unsigned char *p=(const unsigned char *)node->id; *p; p++) {
      if(*p=='.') {
         if(segment_start) return false;
         segment_start=true;
         continue;
      }
      if(!(g_ascii_islower(*p) || g_ascii_isdigit(*p) ||
           (!segment_start && (*p=='_' || *p=='-')))) return false;
      segment_start=false;
   }
   if(segment_start) return false;
   for (const unsigned char *p=(const unsigned char *)node->plugin_id; *p; p++)
      if (*p < 33 || *p > 126 || *p=='[' || *p==']') return false;
   for (const unsigned char *p=(const unsigned char *)node->label; *p; p++)
      if(*p<32 || *p==127) return false;
   return true;
}
bool rr_audio_route_document_addon_put(rr_audio_route_document_t *doc,
   const rr_audio_route_addon_t *node) {
   if (!doc || !document_addon_valid(node) ||
       doc->addon_count > RR_AUDIO_ROUTE_MAX_ADDONS) return false;
   for (unsigned i=0;i<doc->addon_count;i++) {
      if (!strcmp(doc->addons[i].id,node->id)) {
         doc->addons[i]=*node;
         return true;
      }
   }
   if (doc->addon_count==RR_AUDIO_ROUTE_MAX_ADDONS) return false;
   doc->addons[doc->addon_count++]=*node;
   return true;
}
/* Public IC sockets are resolved from the published definition. No host
 * implementation is selected here: the very same links work with
 * GStreamer, GNU Radio and LV2 providers. */
static const rr_compound_graph_t *ic_link_definition(
   const rr_audio_route_document_t *doc,const rr_compound_catalog_t *catalog,
   const char *instance) {
   for(unsigned i=0;doc && i<doc->addon_count;i++) {
      const rr_audio_route_addon_t *node=&doc->addons[i];
      if(strcmp(node->id,instance)) continue;
      const char *id=rr_audio_route_compound_instance_definition(node);
      return id && catalog?rr_compound_catalog_graph(catalog,id):NULL;
   }
   return NULL;
}
static bool ic_link_port(const rr_compound_graph_t *graph,const char *pin,
                         bool output,rr_compound_interface_view_t *out) {
   for(size_t i=0;graph && i<rr_compound_graph_interface_count(graph);i++) {
      rr_compound_interface_view_t port={0};
      if(rr_compound_graph_interface_at(graph,i,&port) &&
         port.output==output && port.id && !strcmp(port.id,pin)) {
         if(out) *out=port;
         return true;
      }
   }
   return false;
}
static bool ic_link_identifier_valid(const char *s,size_t capacity,bool pin) {
   if(!s || !memchr(s,0,capacity) || !*s) return false;
   const size_t length=strlen(s);
   if(pin && (s[0]==' ' || s[length-1]==' ')) return false;
   for(const unsigned char *p=(const unsigned char *)s;*p;p++)
      if(*p<(pin?32:33) || *p>126 || *p=='[' || *p==']' || *p=='\\')
         return false;
   return true;
}
/* Only these native 16 kHz ports have an implemented host adapter.
 * Resolve the stable rig UUID, never a display alias or arbitrary name.
 * Other native ports must wait for their actual backend registration. */
/* Only real server-owned endpoints with an installed runtime adapter
 * qualify as native IC cables. Names are rig UUID scoped; a display alias
 * or a client soundcard is never sufficient. */
static bool ic_link_native_port(const rr_audio_route_document_t *doc,
   const char *node,const char *pin,bool output,uint32_t *signal,uint32_t *rate) {
   if(!doc || !node || !pin) return false;
   /* Native MESSAGE ports are exact revisioned add-on identities;
    * route names or matching labels never synthesize a remote endpoint. */
   for(unsigned i=0;i<doc->addon_count;i++) {
      const rr_audio_route_addon_t *a=&doc->addons[i];
      if(strcmp(a->id,node))continue;
      return rr_audio_route_message_trunk_pin(a,pin,output,signal,rate) ||
             rr_audio_route_message_local_pin(a,pin,output,signal,rate) ||
             rr_audio_route_rpc_pin(a,pin,output,signal,rate) ||
             rr_audio_route_remote_pcm_pin(a,pin,output,signal,rate) ||
             rr_audio_route_cv_pin(a,pin,output,signal,rate);
   }
   for(unsigned i=0;i<doc->rig_count;i++) {
      const char *uuid=doc->rigs[i].uuid;
      static const struct {
         const char *suffix,*pin;
         bool output;
         uint32_t rate;
      } sockets[]={
         {"mix.rx.lq","PCM OUT",true,16000},
         {"mix.rx.hq","PCM OUT",true,0},
         {"transport.pcm.in","PCM IN",false,16000},
         {"transport.pcm.in.hq","PCM IN",false,0},
         /* HQ physical playback mixer is separate from the network
          * encoder and remains gated by its ordinary soundcard cable. */
         {"mix.tx.hq","PCM IN",false,0}
      };
      /* Ordinary rig CAT block remains separate; TCI contributes only
       * typed media sockets to this same revisioned routing document.
       * An unknown UUID cannot authorize a synthetic endpoint. */
      static const struct {
         const char *suffix,*pin;
         bool output;
         uint32_t signal;
      } tci[]={
         {"rx","RX L",true,RR_SIGNAL_PCM},
         {"rx","RX R",true,RR_SIGNAL_PCM},
         {"tx","TX L",false,RR_SIGNAL_PCM},
         {"tx","TX R",false,RR_SIGNAL_PCM},
         {"iq","IQ OUT",true,RR_SIGNAL_IQ},
         {"waterfall","IQ IN",false,RR_SIGNAL_IQ},
         {"waterfall","WF OUT",true,RR_SIGNAL_SPECTRUM}
      };
      for(size_t s=0;s<G_N_ELEMENTS(tci);s++) {
         char endpoint[96];
         int n=g_snprintf(endpoint,sizeof(endpoint),"tci.%s.%s",
                          uuid,tci[s].suffix);
         if(n<=0 || n>=(int)sizeof(endpoint) ||
            strcmp(endpoint,node) || strcmp(pin,tci[s].pin) ||
            output!=tci[s].output)continue;
         if(signal)*signal=tci[s].signal;
         if(rate)*rate=0; /* Negotiated by the live TCI media worker. */
         return true;
      }
      /* The 48 kHz/HQ mixer ports are already executable. Accept exact
       * matching L/R ports; unconnected lanes never receive TCI PCM. */
      for(unsigned ch=0;ch<2;ch++) {
         char endpoint[96];
         g_snprintf(endpoint,sizeof(endpoint),"%s.mix.rx.hq",uuid);
         if(!strcmp(node,endpoint) && !output &&
            !strcmp(pin,ch?"R IN":"L IN")) {
            if(signal)*signal=RR_SIGNAL_PCM;
            if(rate)*rate=0;
            return true;
         }
         g_snprintf(endpoint,sizeof(endpoint),"%s.mix.tx.hq",uuid);
         if(!strcmp(node,endpoint) && output &&
            !strcmp(pin,ch?"R OUT":"L OUT")) {
            if(signal)*signal=RR_SIGNAL_PCM;
            if(rate)*rate=0;
            return true;
         }
      }
      for(size_t s=0;s<G_N_ELEMENTS(sockets);s++) {
         const typeof(sockets[0]) *p=&sockets[s];
         if(output!=p->output || strcmp(pin,p->pin)) continue;
         char endpoint[128];
         g_snprintf(endpoint,sizeof(endpoint),"%s.%s",uuid,p->suffix);
         if(strcmp(node,endpoint)) continue;
         if(signal) *signal=3u;
         if(rate) *rate=p->rate;
         return true;
      }
   }
   return false;
}
static bool ic_link_validate(const rr_audio_route_document_t *doc,
   const rr_compound_catalog_t *catalog,const rr_audio_route_ic_link_t *link,
   char *error,size_t capacity) {
   if(!doc || !link ||
      !ic_link_identifier_valid(link->source,sizeof(link->source),false) ||
      !ic_link_identifier_valid(link->source_pin,sizeof(link->source_pin),true) ||
      !ic_link_identifier_valid(link->target,sizeof(link->target),false) ||
      !ic_link_identifier_valid(link->target_pin,sizeof(link->target_pin),true) ||
      !strcmp(link->source,link->target)) goto bad;
   const rr_compound_graph_t *from=ic_link_definition(doc,catalog,link->source);
   const rr_compound_graph_t *to=ic_link_definition(doc,catalog,link->target);
   const rr_audio_route_addon_t *from_switch=document_switch(doc,link->source);
   const rr_audio_route_addon_t *to_switch=document_switch(doc,link->target);
   bool from_cv=false,to_cv=false;
   bool from_message=false,to_message=false;
   bool from_remote_pcm=false,to_remote_pcm=false;
   for(unsigned i=0;i<doc->addon_count;i++) {
      const rr_audio_route_addon_t *a=&doc->addons[i];
      if(!strcmp(a->id,link->source)) {
         from_cv=rr_audio_route_cv_pin(a,link->source_pin,
                                       true,NULL,NULL);
         from_message=rr_audio_route_message_trunk_pin(a,link->source_pin,
                          true,NULL,NULL) ||
                      rr_audio_route_message_local_pin(a,link->source_pin,
                          true,NULL,NULL) ||
                      rr_audio_route_rpc_pin(a,link->source_pin,true,NULL,NULL);
         from_remote_pcm=rr_audio_route_remote_pcm_pin(a,link->source_pin,
                          true,NULL,NULL);
      }
      if(!strcmp(a->id,link->target)) {
         to_cv=rr_audio_route_cv_pin(a,link->target_pin,
                                    false,NULL,NULL);
         to_message=rr_audio_route_message_trunk_pin(a,link->target_pin,
                          false,NULL,NULL) ||
                    rr_audio_route_message_local_pin(a,link->target_pin,
                          false,NULL,NULL) ||
                    rr_audio_route_rpc_pin(a,link->target_pin,false,NULL,NULL);
         to_remote_pcm=rr_audio_route_remote_pcm_pin(a,link->target_pin,
                          false,NULL,NULL);
      }
   }
   /* Until an IC MESSAGE executor exists, every saved MESSAGE wire
    * must join TWO native MESSAGE adapters. Never show a valid-looking
    * cable that runtime silently drops. */
   if(from_message != to_message)goto bad;
   /* PCM and MESSAGE are independently typed: an audio wire may connect
    * a published native PCM bus to a pair, never to a MESSAGE socket. */
   if((from_remote_pcm && to_message) ||
      (to_remote_pcm && from_message))goto bad;
   /* An authenticated remote PCM receiver may feed local equipment or a
    * deliberately selected local DSP block, never silently become a
    * cross-node PCM repeater. Multi-hop media needs a separately approved
    * media service with its own graph and bandwidth/TTL contract. */
   if(from_remote_pcm && to_remote_pcm)goto bad;
   /* Every native endpoint must be one of the exact sockets owned by
    * the server's executable graph. Never accept opaque arbitrary names. */
   if(!from && !to && !from_switch && !to_switch &&
      !from_message && !to_message && !from_cv && !to_cv &&
      !from_remote_pcm && !to_remote_pcm &&
      !g_str_has_prefix(link->source,"tci.") &&
      !g_str_has_prefix(link->target,"tci.")) {
      if(error && capacity)
         g_snprintf(error,capacity,"Cable has no published IC or native endpoint");
      return false;
   }
   rr_compound_interface_view_t a={0},b={0};
   uint32_t a_type=0,b_type=0,a_rate=0,b_rate=0;
   if(from) {
      if(!ic_link_port(from,link->source_pin,true,&a)) goto bad;
      a_type=a.signal_type; a_rate=a.rate_hz;
   } else if(from_switch) {
      bool control=false;
      if(!rr_audio_route_switch_pin(from_switch,link->source_pin,true,
                                     &a_rate,&control) || control) goto bad;
      a_type=3u;
   } else if(!ic_link_native_port(doc,link->source,link->source_pin,
                                  true,&a_type,&a_rate)) {
      if(error && capacity)
         g_snprintf(error,capacity,"Unregistered IC PCM source %.70s.%.40s (%u rigs)",
                    link->source,link->source_pin,doc->rig_count);
      return false;
   }
   if(to) {
      if(!ic_link_port(to,link->target_pin,false,&b)) {
         if(error && capacity)
            g_snprintf(error,capacity,"IC %s has no public input %s (%zu ports)",
                       link->target,link->target_pin,
                       rr_compound_graph_interface_count(to));
         return false;
      }
      b_type=b.signal_type; b_rate=b.rate_hz;
   } else if(to_switch) {
      bool control=false;
      if(!rr_audio_route_switch_pin(to_switch,link->target_pin,false,
                                     &b_rate,&control) || control) goto bad;
      b_type=3u;
   } else if(!ic_link_native_port(doc,link->target,link->target_pin,
                                  false,&b_type,&b_rate)) {
      if(error && capacity)
         g_snprintf(error,capacity,"IC destination %s is not registered",link->target);
      return false;
   }
   /* An incoming remote trunk may end only at a local MESSAGE sink
    * (or a future explicitly implemented local processor), not another
    * remote outbound trunk. The authenticated mesh owns multi-hop routing;
    * graph-to-graph forwarding would create unbounded application loops. */
   for(unsigned ai=0;ai<doc->addon_count;ai++) {
      const rr_audio_route_addon_t *src=&doc->addons[ai];
      if(strcmp(src->id,link->source) ||
         (strcmp(src->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_IN_PLUGIN) &&
          strcmp(src->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN)))
         continue;
      for(unsigned bi=0;bi<doc->addon_count;bi++) {
         const rr_audio_route_addon_t *dst=&doc->addons[bi];
         if(!strcmp(dst->id,link->target) &&
            (!strcmp(dst->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_OUT_PLUGIN) ||
             !strcmp(dst->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN)))
            goto bad;
      }
   }
   if(from_cv || to_cv) {
      /* CV cannot be joined to PCM/MESSAGE, and may not form an
       * instantaneous feedback cycle through chained slew operators.
       * Every named source/endpoint is validated by native port lookup. */
      if(!from_cv || !to_cv)goto bad;
      char visited[RR_AUDIO_ROUTE_MAX_IC_LINKS+1][96]={{0}};
      unsigned head=0,tail=1;
      g_strlcpy(visited[0],link->target,sizeof(visited[0]));
      while(head<tail) {
         const char *current=visited[head++];
         if(!strcmp(current,link->source))goto bad;
         for(unsigned j=0;j<doc->ic_link_count;j++) {
            const rr_audio_route_ic_link_t *edge=&doc->ic_links[j];
            if(!strcmp(edge->source,current) &&
               tail<RR_AUDIO_ROUTE_MAX_IC_LINKS+1) {
               bool seen=false;
               for(unsigned k=0;k<tail;k++)
                  if(!strcmp(visited[k],edge->target)){seen=true;break;}
               if(!seen)g_strlcpy(visited[tail++],edge->target,
                                    sizeof(visited[0]));
            }
         }
      }
   }
   if(a_type!=b_type || (a_rate && b_rate && a_rate!=b_rate)) {
      if(error && capacity)
         g_snprintf(error,capacity,"IC PCM cable format mismatch source=%u/%u dest=%u/%u",
                    a_type,a_rate,b_type,b_rate);
      return false;
   }
   /* A native HQ socket can never silently accept 16k or resample it.
    * The worker host confirms the exact 44.1/48k clock at activation. */
   if(((!from && g_str_has_suffix(link->source,"mix.rx.hq")) ||
       (!to && (g_str_has_suffix(link->target,"transport.pcm.in.hq") ||
                 g_str_has_suffix(link->target,"mix.tx.hq")))) &&
      ((from && a_rate!=44100 && a_rate!=48000) ||
       (to && b_rate!=44100 && b_rate!=48000))) goto bad;
   /* Two producers to a nonmixing public input are never valid. */
   if((to && !b.allow_mix) || to_switch || to_message || to_cv)
      for(unsigned i=0;i<doc->ic_link_count;i++) {
         const rr_audio_route_ic_link_t *old=&doc->ic_links[i];
         if(old==link) continue;
         if(!strcmp(old->target,link->target) &&
            !strcmp(old->target_pin,link->target_pin) &&
            (strcmp(old->source,link->source) ||
             strcmp(old->source_pin,link->source_pin))) goto bad;
      }
   return true;
bad:
   if(error && capacity)
      g_snprintf(error,capacity,"Invalid IC cable %.70s.%.40s -> %.70s.%.40s",
         link?link->source:"",link?link->source_pin:"",
         link?link->target:"",link?link->target_pin:"");
   return false;
}
bool rr_audio_route_document_ic_link_put(rr_audio_route_document_t *doc,
   const rr_audio_route_ic_link_t *link,char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!doc || !link || doc->ic_link_count>RR_AUDIO_ROUTE_MAX_IC_LINKS)
      return false;
   rr_compound_catalog_t *catalog=doc->compound_catalog[0]?
      rr_compound_catalog_parse(doc->compound_catalog,error,capacity):NULL;
   bool ok=ic_link_validate(doc,catalog,link,error,capacity);
   if(ok) for(unsigned i=0;i<doc->ic_link_count;i++) {
      const rr_audio_route_ic_link_t *old=&doc->ic_links[i];
      if(!strcmp(old->source,link->source) &&
         !strcmp(old->source_pin,link->source_pin) &&
         !strcmp(old->target,link->target) &&
         !strcmp(old->target_pin,link->target_pin)) {
         rr_compound_catalog_free(catalog);
         return true; /* idempotent cable insertion */
      }
   }
   if(ok && doc->ic_link_count<RR_AUDIO_ROUTE_MAX_IC_LINKS)
      doc->ic_links[doc->ic_link_count++]=*link;
   else ok=false;
   rr_compound_catalog_free(catalog);
   return ok;
}
static bool tci_lane_connected(const rr_audio_route_document_t *doc,
                              const char *uuid,unsigned channel,bool tx) {
   if(!doc || !uuid || !*uuid || channel>1u ||
      strlen(uuid)>60u || doc->ic_link_count>RR_AUDIO_ROUTE_MAX_IC_LINKS)
      return false;
   char tci_id[96],mixer_id[96];
   g_snprintf(tci_id,sizeof(tci_id),"tci.%s.%s",uuid,tx?"tx":"rx");
   g_snprintf(mixer_id,sizeof(mixer_id),"%s.mix.%s.hq",
              uuid,tx?"tx":"rx");
   const char *tci_pin=tx?(channel?"TX R":"TX L"):
                           (channel?"RX R":"RX L");
   const char *mixer_pin=tx?(channel?"R OUT":"L OUT"):
                             (channel?"R IN":"L IN");
   for(unsigned i=0;i<doc->ic_link_count;i++) {
      const rr_audio_route_ic_link_t *link=&doc->ic_links[i];
      if(!strcmp(link->source,tx?mixer_id:tci_id) &&
         !strcmp(link->source_pin,tx?mixer_pin:tci_pin) &&
         !strcmp(link->target,tx?tci_id:mixer_id) &&
         !strcmp(link->target_pin,tx?tci_pin:mixer_pin))
         return true;
   }
   return false;
}
bool rr_audio_route_document_tci_iq_connected(const rr_audio_route_document_t *doc,
                                               const char *uuid) {
   if(!doc || !uuid || !*uuid || strlen(uuid)>60u ||
      doc->ic_link_count>RR_AUDIO_ROUTE_MAX_IC_LINKS)return false;
   char source[96];
   g_snprintf(source,sizeof(source),"tci.%s.iq",uuid);
   for(unsigned i=0;i<doc->ic_link_count;i++) {
      const rr_audio_route_ic_link_t *link=&doc->ic_links[i];
      if(!strcmp(link->source,source) &&
         !strcmp(link->source_pin,"IQ OUT"))
         return true;
   }
   return false;
}
bool rr_audio_route_document_tci_waterfall(const rr_audio_route_document_t *doc,
                                           const char *uuid) {
   if(!doc || !uuid || !*uuid || strlen(uuid)>60u ||
      doc->ic_link_count>RR_AUDIO_ROUTE_MAX_IC_LINKS)return false;
   char source[96],target[96];
   g_snprintf(source,sizeof(source),"tci.%s.iq",uuid);
   g_snprintf(target,sizeof(target),"tci.%s.waterfall",uuid);
   for(unsigned i=0;i<doc->ic_link_count;i++) {
      const rr_audio_route_ic_link_t *link=&doc->ic_links[i];
      if(!strcmp(link->source,source) && !strcmp(link->source_pin,"IQ OUT") &&
         !strcmp(link->target,target) && !strcmp(link->target_pin,"IQ IN"))
         return true;
   }
   return false;
}
bool rr_audio_route_document_tci_rx_channel(const rr_audio_route_document_t *doc,
                                            const char *uuid,unsigned channel) {
   return tci_lane_connected(doc,uuid,channel,false);
}
bool rr_audio_route_document_tci_tx_channel(const rr_audio_route_document_t *doc,
                                            const char *uuid,unsigned channel) {
   return tci_lane_connected(doc,uuid,channel,true);
}
bool rr_audio_route_document_ic_link_remove(rr_audio_route_document_t *doc,
   const rr_audio_route_ic_link_t *link) {
   if(!doc || !link || doc->ic_link_count>RR_AUDIO_ROUTE_MAX_IC_LINKS)
      return false;
   for(unsigned i=0;i<doc->ic_link_count;i++) {
      const rr_audio_route_ic_link_t *old=&doc->ic_links[i];
      if(strcmp(old->source,link->source) ||
         strcmp(old->source_pin,link->source_pin) ||
         strcmp(old->target,link->target) ||
         strcmp(old->target_pin,link->target_pin)) continue;
      memmove(&doc->ic_links[i],&doc->ic_links[i+1],
              (--doc->ic_link_count-i)*sizeof(doc->ic_links[0]));
      memset(&doc->ic_links[doc->ic_link_count],0,sizeof(doc->ic_links[0]));
      return true;
   }
   return false;
}
bool rr_audio_route_compound_instance_set_label(rr_audio_route_document_t *doc,
   const char *instance,const char *label) {
   if(!doc || !instance || !label || strlen(label)>=sizeof(doc->addons[0].label) ||
      !g_utf8_validate(label,-1,NULL)) return false;
   for(const unsigned char *p=(const unsigned char *)label;*p;p++)
      if(*p<32 || *p==127) return false;
   for(unsigned i=0;i<doc->addon_count;i++) {
      rr_audio_route_addon_t *addon=&doc->addons[i];
      if(strcmp(addon->id,instance) ||
         strcmp(addon->plugin_id,RR_AUDIO_ROUTE_IC_PLUGIN) ||
         !g_str_has_prefix(addon->state,"definition-id=")) continue;
      g_strlcpy(addon->label,label,sizeof(addon->label));
      return true;
   }
   return false;
}
bool rr_audio_route_document_addon_remove(rr_audio_route_document_t *doc,
   const char *id) {
   if (!doc || !id || doc->addon_count > RR_AUDIO_ROUTE_MAX_ADDONS) return false;
   for(unsigned i=0;i<doc->addon_count;i++) if(!strcmp(doc->addons[i].id,id)) {
      /* Removing a placed IC must retire its explicit parent cables as
       * part of the same graph transaction, never leave dangling edges. */
      for(unsigned j=0;j<doc->ic_link_count;) {
         rr_audio_route_ic_link_t *edge=&doc->ic_links[j];
         if (strcmp(edge->source,id) && strcmp(edge->target,id)) {
            j++;
            continue;
         }
         memmove(edge,edge+1,(--doc->ic_link_count-j)*sizeof(*edge));
         memset(&doc->ic_links[doc->ic_link_count],0,sizeof(*edge));
      }
      memmove(&doc->addons[i],&doc->addons[i+1],
         (doc->addon_count-i-1)*sizeof(doc->addons[0]));
      memset(&doc->addons[--doc->addon_count],0,sizeof(doc->addons[0]));
      return true;
   }
   return false;
}
/* Definition identity remains shared, while every IC is a distinct
 * serialized instance whose worker path will be based on its unique ID.
 * Nodes cannot execute from catalog publication or document deserialization. */
const char *rr_audio_route_compound_instance_definition(
   const rr_audio_route_addon_t *node) {
   static const char prefix[]="definition-id=";
   return node && !strcmp(node->plugin_id,RR_AUDIO_ROUTE_IC_PLUGIN) &&
      g_str_has_prefix(node->state,prefix) && node->state[sizeof(prefix)-1] ?
      node->state+sizeof(prefix)-1 : NULL;
}
bool rr_audio_route_compound_instance_add(rr_audio_route_document_t *doc,
   const char *definition_id, unsigned parent_page, double x, double y,
   char *instance_id, size_t instance_capacity,
   char *error, size_t capacity) {
   if(error && capacity) *error=0;
   if(!doc || !definition_id || !*definition_id ||
      doc->addon_count>=RR_AUDIO_ROUTE_MAX_ADDONS ||
      !isfinite(x) || !isfinite(y) || x<0. || y<0. ||
      x>100000. || y>100000.) return false;
   bool routing=false;
   for(unsigned i=0;i<doc->page_count;i++)
      if(doc->pages[i].id==parent_page &&
         doc->pages[i].type==RR_AUDIO_PAGE_ROUTING) routing=true;
   if(!routing) return false;
   rr_compound_catalog_t *catalog=doc->compound_catalog[0] ?
      rr_compound_catalog_parse(doc->compound_catalog,error,capacity) : NULL;
   const rr_compound_graph_t *definition=catalog ?
      rr_compound_catalog_graph(catalog,definition_id):NULL;
   if(!definition) {
      if(error && capacity) g_snprintf(error,capacity,
         "IC definition '%s' is missing or invalid",definition_id);
      rr_compound_catalog_free(catalog);
      return false;
   }
   rr_audio_route_addon_t node={0};
   g_strlcpy(node.plugin_id,RR_AUDIO_ROUTE_IC_PLUGIN,sizeof(node.plugin_id));
   if(strlen(definition_id)+sizeof("definition-id=")>sizeof(node.state)) {
      rr_compound_catalog_free(catalog);
      return false;
   }
   g_snprintf(node.state,sizeof(node.state),"definition-id=%s",definition_id);
   bool unused=false;
   for(unsigned serial=1;serial<100000u;serial++) {
      g_snprintf(node.id,sizeof(node.id),"ic.%u",serial);
      unused=true;
      for(unsigned j=0;j<doc->addon_count;j++)
         if(!strcmp(doc->addons[j].id,node.id)) unused=false;
      if(unused) break;
   }
   node.x=x;node.y=y;
   bool ok=unused && (parent_page==1 ||
      doc->page_block_count<RR_AUDIO_ROUTE_MAX_PAGE_BLOCKS);
   if(ok) ok=rr_audio_route_document_addon_put(doc,&node);
   if(ok && parent_page!=1) {
      rr_audio_route_page_block_t *placement=
         &doc->page_blocks[doc->page_block_count++];
      g_strlcpy(placement->block_id,node.id,sizeof(placement->block_id));
      placement->page_id=parent_page;
   }
   if(ok && instance_id && instance_capacity)
      g_strlcpy(instance_id,node.id,instance_capacity);
   if(!ok && error && capacity)
      g_snprintf(error,capacity,"Cannot allocate a distinct IC instance");
   rr_compound_catalog_free(catalog);
   return ok;
}
const char *rr_audio_route_document_compounds(const rr_audio_route_document_t *doc) {
   return doc ? doc->compound_catalog : NULL;
}
bool rr_audio_route_document_compounds_put(rr_audio_route_document_t *doc,
   const char *serialized, char *error, size_t capacity) {
   if (error && capacity) *error=0;
   if (!doc || !serialized ||
       strnlen(serialized,sizeof(doc->compound_catalog))>=sizeof(doc->compound_catalog))
      return false;
   if (*serialized) {
      rr_compound_catalog_t *catalog=rr_compound_catalog_parse(serialized,error,capacity);
      if (!catalog) return false;
      for(unsigned i=0;i<doc->addon_count;i++) {
         const rr_audio_route_addon_t *node=&doc->addons[i];
         if(strcmp(node->plugin_id,RR_AUDIO_ROUTE_IC_PLUGIN)) continue;
         const char *id=rr_audio_route_compound_instance_definition(node);
         if(!id || !rr_compound_catalog_graph(catalog,id)) {
            if(error && capacity)
               g_snprintf(error,capacity,"IC %s references a missing definition",node->id);
            rr_compound_catalog_free(catalog);
            return false;
         }
      }
      for(unsigned i=0;i<doc->ic_link_count;i++)
         if(!ic_link_validate(doc,catalog,&doc->ic_links[i],error,capacity)) {
            rr_compound_catalog_free(catalog);
            return false;
         }
      rr_compound_catalog_free(catalog);
   } else for(unsigned i=0;i<doc->addon_count;i++)
      if(!strcmp(doc->addons[i].plugin_id,RR_AUDIO_ROUTE_IC_PLUGIN)) {
         if(error && capacity)
            g_snprintf(error,capacity,"Cannot clear the catalog while ICs exist");
         return false;
      }
   g_strlcpy(doc->compound_catalog,serialized,sizeof(doc->compound_catalog));
   return true;
}
void rr_audio_route_document_init(rr_audio_route_document_t *doc) {
   if (!doc) {
      return;
   }
   memset(doc, 0, sizeof(*doc));
   doc->page_count = 1;
   doc->next_page_id = 2;
   doc->pages[0].id = 1;
   doc->defaults = disconnected_rig_state();
}
static bool document_page_text_valid(const char *s, size_t capacity) {
   if (!s || strlen(s) >= capacity || !g_utf8_validate(s, -1, NULL)) {
      return false;
   }
   for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
      if (*p < 32 || *p == 127) {
         return false;
      }
   }
   return true;
}
bool rr_audio_route_pages_reorder(rr_audio_route_document_t *doc, const unsigned *ids, size_t count) {
   if (!doc || !ids || count != doc->page_count || count > RR_AUDIO_ROUTE_MAX_PAGES) {
      return false;
   }
   rr_audio_route_page_t ordered[RR_AUDIO_ROUTE_MAX_PAGES];
   bool seen[RR_AUDIO_ROUTE_MAX_PAGES] = {false};
   for (size_t i = 0; i < count; i++) {
      unsigned j = 0;
      while (j < count && doc->pages[j].id != ids[i]) {
         j++;
      }
      if (j == count || seen[j]) {
         return false;
      }
      seen[j] = true;
      ordered[i] = doc->pages[j];
   }
   memcpy(doc->pages, ordered, count * sizeof(ordered[0]));
   return true;
}
bool rr_audio_route_page_valid(const rr_audio_route_document_t *doc, unsigned id) {
   if (!doc || !id) {
      return false;
   }
   for (unsigned i = 0; i < doc->page_count; i++) {
      if (doc->pages[i].id == id) {
         return true;
      }
   }
   return false;
}
bool rr_audio_route_page_add(rr_audio_route_document_t *doc, const char *title, const char *description, unsigned *id) {
   if (!doc || doc->page_count >= RR_AUDIO_ROUTE_MAX_PAGES || !doc->next_page_id || !document_page_text_valid(title, 80) ||
       !document_page_text_valid(description, 256)) {
      return false;
   }
   rr_audio_route_page_t *page = &doc->pages[doc->page_count++];
   *page = (rr_audio_route_page_t){.id = doc->next_page_id++};
   g_strlcpy(page->title, title, sizeof(page->title));
   g_strlcpy(page->description, description, sizeof(page->description));
   if (id) {
      *id = page->id;
   }
   return true;
}
bool rr_audio_route_page_update(rr_audio_route_document_t *doc, unsigned id, const char *title, const char *description) {
   if (!doc || !document_page_text_valid(title, 80) || !document_page_text_valid(description, 256)) {
      return false;
   }
   for (unsigned i = 0; i < doc->page_count; i++) {
      if (doc->pages[i].id == id) {
         g_strlcpy(doc->pages[i].title, title, sizeof(doc->pages[i].title));
         g_strlcpy(doc->pages[i].description, description, sizeof(doc->pages[i].description));
         return true;
      }
   }
   return false;
}
/* Resolve the one independent sound-card block represented by a page
 * placement. A duplicate/ambiguous identity must fail closed. */
static int page_soundcard_index(const rr_audio_route_document_t *doc, const char *block_id) {
   int found = -1;
   for (unsigned i = 0; i < doc->capture_count; i++) {
      const rr_audio_route_capture_node_t *card = &doc->captures[i];
      const rr_audio_route_sink_node_t *sink = card->sink_ref &&
         card->sink_ref <= doc->sink_count ? &doc->sinks[card->sink_ref - 1] : NULL;
      char id[320];
      if (card->virtual_slot)
         g_snprintf(id, sizeof(id), "virtual:rrserver-dsp%u", card->virtual_slot - 1u);
      else
         g_snprintf(id, sizeof(id), "soundcard:%s",
                    card->name[0] ? card->name : sink ? sink->name : "unavailable");
      if (!strcmp(id, block_id)) {
         if (found >= 0) return -1; /* ambiguous */
         found = (int)i;
      }
   }
   return found;
}
/* Delete a standalone card and remove its explicit audio connections.
 * This operates only on a private document candidate, never on the server. */
static void page_soundcard_drop(rr_audio_route_document_t *doc, unsigned index) {
   const unsigned sink_ref = doc->captures[index].sink_ref;
   for (unsigned e = 0; e < doc->capture_edge_count;) {
      rr_audio_route_capture_edge_t *edge = &doc->capture_edges[e];
      if (edge->capture_index == index) {
         memmove(edge, edge + 1,
                 (--doc->capture_edge_count - e) * sizeof(*edge));
         continue;
      }
      if (edge->capture_index > index) edge->capture_index--;
      e++;
   }
   memmove(&doc->captures[index], &doc->captures[index + 1],
           (doc->capture_count - index - 1) * sizeof(doc->captures[0]));
   doc->capture_count--;
   if (!sink_ref) return;
   const unsigned sink_index = sink_ref - 1u;
   for (unsigned e = 0; e < doc->sink_edge_count;) {
      rr_audio_route_sink_edge_t *edge = &doc->sink_edges[e];
      if (edge->sink_index == sink_index) {
         memmove(edge, edge + 1,
                 (--doc->sink_edge_count - e) * sizeof(*edge));
         continue;
      }
      if (edge->sink_index > sink_index) edge->sink_index--;
      e++;
   }
   memmove(&doc->sinks[sink_index], &doc->sinks[sink_index + 1],
           (doc->sink_count - sink_index - 1) * sizeof(doc->sinks[0]));
   doc->sink_count--;
   for (unsigned i = 0; i < doc->capture_count; i++) {
      unsigned *ref = &doc->captures[i].sink_ref;
      if (*ref == sink_ref) *ref = 0;
      else if (*ref > sink_ref) (*ref)--;
   }
}
/* Only an empty page may be deleted by default. Explicit destructive
 * deletion is limited to independent sound-card blocks and trunk pairs
 * wholly within the page. Rig-owned CAT/PTT/VFO, modems, SDR workers,
 * and cross-page trunk peers must first be moved/removed individually. */
bool rr_audio_route_page_remove(rr_audio_route_document_t *doc, unsigned id, bool delete_blocks) {
   if (!doc || id == 1 || !rr_audio_route_page_valid(doc, id)) return false;
   rr_audio_route_document_t *candidate = g_memdup2(doc, sizeof(*doc));
   if (!candidate) return false;
   bool ok = true;
   for (unsigned i = 0; ok && i < candidate->page_block_count; i++) {
      const rr_audio_route_page_block_t *placement = &candidate->page_blocks[i];
      if (placement->page_id != id) continue;
      const int card_index = delete_blocks ?
         page_soundcard_index(candidate, placement->block_id) : -1;
      if (card_index < 0) {
         ok = false;
         break;
      }
      /* A playback sink shared with another card is not exclusively
       * owned by this page. Never erase another card's audio resource. */
      const unsigned sink_ref = candidate->captures[card_index].sink_ref;
      for (unsigned j = 0; sink_ref && j < candidate->capture_count; j++)
         if (j != (unsigned)card_index &&
             candidate->captures[j].sink_ref == sink_ref) ok = false;
   }
   for (unsigned i = 0; ok && i < candidate->trunk_count; i++) {
      const rr_audio_route_trunk_t *trunk = &candidate->trunks[i];
      if ((trunk->page[0] == id || trunk->page[1] == id) &&
          (!delete_blocks || trunk->page[0] != id || trunk->page[1] != id))
         ok = false;
   }
   /* Delete referenced standalone cards in descending index order, so
    * sink/capture indices and the physical cabling stay consistent. */
   if (ok && delete_blocks) {
      for (unsigned i = candidate->capture_count; i > 0; i--) {
         const rr_audio_route_capture_node_t *card = &candidate->captures[i - 1];
         const rr_audio_route_sink_node_t *sink = card->sink_ref &&
            card->sink_ref <= candidate->sink_count ?
            &candidate->sinks[card->sink_ref - 1] : NULL;
         char block_id[320];
         if (card->virtual_slot)
            g_snprintf(block_id,sizeof(block_id),"virtual:rrserver-dsp%u",card->virtual_slot - 1u);
         else
            g_snprintf(block_id,sizeof(block_id),"soundcard:%s",
                       card->name[0] ? card->name : sink ? sink->name : "unavailable");
         for (unsigned p = 0; p < candidate->page_block_count; p++)
            if (candidate->page_blocks[p].page_id == id &&
                !strcmp(candidate->page_blocks[p].block_id, block_id)) {
               page_soundcard_drop(candidate,i - 1);
               break;
            }
      }
      for (unsigned i = 0; i < candidate->trunk_count;) {
         if (candidate->trunks[i].page[0] == id && candidate->trunks[i].page[1] == id) {
            memmove(&candidate->trunks[i],&candidate->trunks[i + 1],
                    (--candidate->trunk_count - i) * sizeof(candidate->trunks[0]));
            continue;
         }
         i++;
      }
   }
   if (ok) {
      for (unsigned i = 0; i < candidate->page_block_count;) {
         if (candidate->page_blocks[i].page_id == id) {
            memmove(&candidate->page_blocks[i],&candidate->page_blocks[i + 1],
                    (--candidate->page_block_count - i) * sizeof(candidate->page_blocks[0]));
            continue;
         }
         i++;
      }
      for (unsigned i = 0; i < candidate->page_count; i++) {
         if (candidate->pages[i].id != id) continue;
         memmove(&candidate->pages[i],&candidate->pages[i + 1],
                 (--candidate->page_count - i) * sizeof(candidate->pages[0]));
         break;
      }
      char *snapshot = rr_audio_route_document_format(candidate);
      rr_audio_route_document_t *verified = g_new0(rr_audio_route_document_t, 1);
      ok = snapshot && verified &&
           rr_audio_route_document_parse(snapshot, verified, NULL, 0);
      g_free(verified);
      g_free(snapshot);
   }
   if (ok) *doc = *candidate;
   g_free(candidate);
   return ok;
}
unsigned rr_audio_route_page_of(const rr_audio_route_document_t *doc, const char *block_id) {
   if (!doc || !block_id) {
      return 1;
   }
   for (unsigned i = 0; i < doc->page_block_count; i++) {
      if (!strcmp(doc->page_blocks[i].block_id, block_id)) {
         return doc->page_blocks[i].page_id;
      }
   }
   return 1;
}
static rr_audio_page_type_t audio_page_domain(const rr_audio_route_document_t *doc,
   unsigned page) {
   if (!doc || !page) return RR_AUDIO_PAGE_ROUTING;
   for (unsigned i=0;i<doc->page_count;i++)
      if (doc->pages[i].id==page) return doc->pages[i].type;
   return RR_AUDIO_PAGE_ROUTING;
}
static bool audio_page_is_routing(const rr_audio_route_document_t *doc,unsigned page) {
   return rr_audio_route_page_valid(doc,page) &&
      audio_page_domain(doc,page)==RR_AUDIO_PAGE_ROUTING;
}
/* Specialized page membership is deliberately explicit: no native graph
 * element can accidentally appear on an ordinary PCM page or cross into
 * another subprocess runtime. Unknown add-ons stay routing-only. */
static rr_audio_page_type_t audio_typed_addon_domain(
   const rr_audio_route_document_t *doc,const char *id) {
   if(!doc || !id) return RR_AUDIO_PAGE_ROUTING;
   for(unsigned i=0;i<doc->addon_count;i++) {
      const rr_audio_route_addon_t *node=&doc->addons[i];
      if(strcmp(node->id,id)) continue;
      if(g_str_has_prefix(node->plugin_id,"gst:"))
         return RR_AUDIO_PAGE_GSTREAMER;
      if(g_str_has_prefix(node->plugin_id,"lv2:"))
         return RR_AUDIO_PAGE_LV2;
      if(g_str_has_prefix(node->plugin_id,"gr:"))
         return RR_AUDIO_PAGE_GNURADIO;
      break;
   }
   return RR_AUDIO_PAGE_ROUTING;
}
static bool audio_block_page_compatible(const rr_audio_route_document_t *doc,
   const char *id,unsigned page) {
   if(!rr_audio_route_page_valid(doc,page)) return false;
   const rr_audio_page_type_t target=audio_page_domain(doc,page);
   if(target!=RR_AUDIO_PAGE_ROUTING)
      return audio_typed_addon_domain(doc,id)==target;
   return audio_typed_addon_domain(doc,id)==RR_AUDIO_PAGE_ROUTING;
}
bool rr_audio_route_page_move(rr_audio_route_document_t *doc, const char *block_id, unsigned page) {
   if (!doc || !block_id || !*block_id || strlen(block_id) >= 128 ||
       !audio_block_page_compatible(doc,block_id,page)) {
      return false;
   }
   for (unsigned i = 0; i < doc->page_block_count; i++) {
      if (!strcmp(doc->page_blocks[i].block_id, block_id)) {
         doc->page_blocks[i].page_id = page;
         return true;
      }
   }
   if (page == 1) {
      return true;
   }
   if (doc->page_block_count >= RR_AUDIO_ROUTE_MAX_PAGE_BLOCKS) {
      return false;
   }
   rr_audio_route_page_block_t *placement = &doc->page_blocks[doc->page_block_count++];
   g_strlcpy(placement->block_id, block_id, sizeof(placement->block_id));
   placement->page_id = page;
   return true;
}
bool rr_audio_route_trunk_add(rr_audio_route_document_t *doc, unsigned page, double x, double y, unsigned *index) {
   if (!doc || !audio_page_is_routing(doc, page) || doc->trunk_count >= RR_AUDIO_ROUTE_MAX_TRUNKS || !isfinite(x) || !isfinite(y) || x < 0 || y < 0 ||
       x > 99000 || y > 99000) {
      return false;
   }
   unsigned serial = 1;
   bool collision;
   char id[64];
   do {
      collision = false;
      g_snprintf(id, sizeof(id), "trunk.%u", serial++);
      for (unsigned i = 0; i < doc->trunk_count; i++) {
         if (!strcmp(doc->trunks[i].id, id)) {
            collision = true;
         }
      }
   } while (collision && serial < RR_AUDIO_ROUTE_MAX_TRUNKS * 4u);
   if (collision) {
      return false;
   }
   rr_audio_route_trunk_t *t = &doc->trunks[doc->trunk_count];
   *t = (rr_audio_route_trunk_t){0};
   g_strlcpy(t->id, id, sizeof(t->id));
   t->page[0] = t->page[1] = page;
   t->x[0] = x;
   t->y[0] = y;
   t->x[1] = x + 240.;
   t->y[1] = y;
   if (index) {
      *index = doc->trunk_count;
   }
   doc->trunk_count++;
   return true;
}
static bool audio_compound_face_valid(const rr_audio_route_face_control_t *c) {
   return c && *c->id && document_page_text_valid(c->id,sizeof(c->id)) &&
      document_page_text_valid(c->label,sizeof(c->label)) && c->kind<=5 &&
      isfinite(c->x) && isfinite(c->y) &&
      c->x>=0. && c->y>=0. && c->x<=100000. && c->y<=100000.;
}
static bool audio_trunk_label_valid(const char *label) {
   if (!label || !g_utf8_validate(label, -1, NULL) || strlen(label) >= sizeof(((rr_audio_route_trunk_t *)0)->label))
      return false;
   for (const unsigned char *p = (const unsigned char *)label; *p; ++p)
      if (*p < 32 || *p == 127) return false;
   return true;
}
bool rr_audio_route_trunk_set_label(rr_audio_route_document_t *doc, unsigned index, const char *label) {
   if (!doc || index >= doc->trunk_count || !audio_trunk_label_valid(label)) return false;
   g_strlcpy(doc->trunks[index].label, label, sizeof(doc->trunks[index].label));
   return true;
}
bool rr_audio_route_trunk_select(rr_audio_route_document_t *doc,
                                  unsigned index, unsigned mode, unsigned selected) {
   if (!doc || index >= doc->trunk_count || mode > 2u ||
       selected > RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS) {
      return false;
   }
   rr_audio_route_trunk_t *t = &doc->trunks[index];
   /* A selection always addresses an existing, stable circuit. 0 is Off.
    * Preserve ordinary trunk behavior for mode 0. */
   if (mode && (t->compound_page || selected > t->circuits)) {
      return false;
   }
   if(mode && mode!=t->switch_mode && !t->switch_common_node[0])
      t->switch_common_face=mode==1u?1u:0u;
   t->switch_mode = mode;
   t->switch_selected = mode ? selected : 0u;
   if (!mode) {
      t->switch_cv_source[0]=0;
      t->switch_cv_pin=0;
      t->switch_cv_face=0;
      t->switch_rate_hz=0;
      t->switch_common_node[0]=0;
      t->switch_common_pin=0;
      t->switch_common_face=0;
   }
   return true;
}
/* Eurorack SELECT: 0..10 V represents the integer circuit number.
 * CV is an alternate control of the same paired A/B trunk, not a second
 * independent selector. A value outside the physical circuit inventory
 * selects Off rather than routing to a nonexistent branch. */
bool rr_audio_route_trunk_select_cv(rr_audio_route_document_t *doc,
                                   unsigned index, double volts) {
   if (!doc || index >= doc->trunk_count || !isfinite(volts) ||
       volts < 0.0 || volts > 10.0)
      return false;
   rr_audio_route_trunk_t *t=&doc->trunks[index];
   if (!t->switch_mode || t->compound_page) return false;
   unsigned selected=(unsigned)floor(volts+0.5);
   if (selected > t->circuits) selected=0u;
   return rr_audio_route_trunk_select(doc,index,t->switch_mode,selected);
}
bool rr_audio_route_trunk_pcm_link_active(const rr_audio_route_document_t *doc,
   const char *source, unsigned source_pin,
   const char *destination, unsigned destination_pin) {
   if (!doc || !source || !destination) return false;
   /* Multiple selector pairs may share a physical source/sink. One
    * matching active path is sufficient; ordinary trunks do not gate. */
   bool matches=false;
   for (unsigned i=0;i<doc->trunk_count;i++) {
      const rr_audio_route_trunk_t *t=&doc->trunks[i];
      if (!t->switch_mode) continue;
      for (unsigned k=0;k<t->circuits;k++) {
         const rr_audio_route_trunk_circuit_t *ch=&t->channel[k];
         if (ch->type!=3u /* RR_SIGNAL_PCM */ ||
             !*ch->source || !*ch->destination ||
             strcmp(ch->source,source) ||
             strcmp(ch->destination,destination) ||
             ch->source_pin!=source_pin ||
             ch->destination_pin!=destination_pin) continue;
         matches=true;
         if(rr_audio_route_trunk_circuit_active(t,k)) return true;
      }
   }
   return !matches;
}
bool rr_audio_route_trunk_circuit_active(const rr_audio_route_trunk_t *trunk,
                                         unsigned circuit) {
   return trunk && circuit < trunk->circuits &&
          (!trunk->switch_mode ||
           (trunk->switch_selected && circuit + 1u == trunk->switch_selected));
}
bool rr_audio_route_trunk_move(rr_audio_route_document_t *doc, unsigned index, unsigned end, unsigned page) {
   if (!doc || index >= doc->trunk_count || end > 1 || !rr_audio_route_page_valid(doc, page)) {
      return false;
   }
   rr_audio_route_trunk_t *t = &doc->trunks[index];
   /* Compound A/B ownership is edited only by its page transaction.
    * Ordinary Send to Page must never orphan the inner schematic. */
   if (t->compound_page) return false;
   /* Existing local wires must stay on their page. */
   for (unsigned i = 0; i < t->circuits; i++) {
      const rr_audio_route_trunk_circuit_t *ch = &t->channel[i];
      if (ch->source[0] && ((ch->direction == 1 ? 0u : 1u) == end) && rr_audio_route_page_of(doc, ch->source) != page) {
         return false;
      }
      if (ch->destination[0] && ((ch->direction == 1 ? 1u : 0u) == end) && rr_audio_route_page_of(doc, ch->destination) != page) {
         return false;
      }
   }
   t->page[end] = page;
   return true;
}
bool rr_audio_route_trunk_remove(rr_audio_route_document_t *doc, unsigned index) {
   if (!doc || index >= doc->trunk_count) {
      return false;
   }
   /* Do not orphan a named compound by deleting its ordinary trunk pair. */
   if (doc->trunks[index].compound_page) return false;
   /* The caller must disconnect executing routes before destroying a pair. */
   for (unsigned i = 0; i < doc->trunks[index].circuits; i++) {
      if (doc->trunks[index].channel[i].source[0] && doc->trunks[index].channel[i].destination[0]) {
         return false;
      }
   }
   unsigned remain = --doc->trunk_count - index;
   memmove(&doc->trunks[index], &doc->trunks[index + 1], remain * sizeof(doc->trunks[0]));
   memset(&doc->trunks[doc->trunk_count], 0, sizeof(doc->trunks[0]));
   return true;
}

bool rr_audio_route_compound_references(const rr_audio_route_document_t *doc,
   unsigned inside_page,rr_audio_route_ic_references_t *out,
   char *details,size_t capacity) {
   if(!doc || !out || !rr_audio_route_page_valid(doc,inside_page)) return false;
   memset(out,0,sizeof(*out));
   if(details && capacity) details[0]=0;
   char definition[RR_COMPOUND_NAME_MAX];
   g_snprintf(definition,sizeof(definition),"page.%u",inside_page);
   GString *inventory=g_string_new(NULL);
   if(!inventory) return false;
   for(unsigned i=0;i<doc->trunk_count;i++) {
      const rr_audio_route_trunk_t *trunk=&doc->trunks[i];
      if(trunk->compound_page!=inside_page) continue;
      for(unsigned j=0;j<trunk->circuits;j++) {
         const rr_audio_route_trunk_circuit_t *ch=&trunk->channel[j];
         if(ch->direction || ch->source[0] || ch->destination[0])
            out->interface_circuits++;
      }
   }
   for(unsigned i=0;i<doc->addon_count;i++) {
      const rr_audio_route_addon_t *instance=&doc->addons[i];
      const char *ref=rr_audio_route_compound_instance_definition(instance);
      if(!ref || strcmp(ref,definition)) continue;
      out->instances++;
      const unsigned page=rr_audio_route_page_of(doc,instance->id);
      g_string_append_printf(inventory,"Instance %s on Page %u\n",instance->id,page);
      for(unsigned j=0;j<doc->ic_link_count;j++)
         if(!strcmp(doc->ic_links[j].source,instance->id) ||
            !strcmp(doc->ic_links[j].target,instance->id))
            out->wires++;
   }
   rr_compound_catalog_t *catalog=doc->compound_catalog[0]?
      rr_compound_catalog_parse(doc->compound_catalog,NULL,0):NULL;
   if(doc->compound_catalog[0] && !catalog) {
      g_string_free(inventory,TRUE);
      return false;
   }
   for(size_t d=0;catalog && d<rr_compound_catalog_definition_count(catalog);d++) {
      const char *id=rr_compound_catalog_definition_at(catalog,d);
      const rr_compound_graph_t *graph=rr_compound_catalog_graph(catalog,id);
      for(size_t n=0;graph && n<rr_compound_graph_node_count(graph);n++) {
         rr_compound_node_view_t node={0};
         if(rr_compound_graph_node_at(graph,n,&node) && node.compound &&
            node.definition_id && !strcmp(node.definition_id,definition)) {
            out->nested_definitions++;
            g_string_append_printf(inventory,"Nested in %s: %s\n",id,node.instance_id);
         }
      }
   }
   rr_compound_catalog_free(catalog);
   if(out->interface_circuits)
      g_string_append_printf(inventory,"%u connected IC interface circuits\n",
         out->interface_circuits);
   if(out->wires)
      g_string_append_printf(inventory,"%u external IC cables\n",out->wires);
   if(details && capacity) g_strlcpy(details,inventory->str,capacity);
   g_string_free(inventory,TRUE);
   return true;
}
bool rr_audio_route_compound_unwrap_page(rr_audio_route_document_t *doc,
   unsigned inside_page,char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!doc || !rr_audio_route_page_valid(doc,inside_page)) return false;
   unsigned pair=doc->trunk_count;
   for(unsigned i=0;i<doc->trunk_count;i++)
      if(doc->trunks[i].compound_page==inside_page) {
         if(pair!=doc->trunk_count) {
            if(error && capacity) g_snprintf(error,capacity,
               "Multiple IC interfaces own page %u",inside_page);
            return false;
         }
         pair=i;
      }
   if(pair==doc->trunk_count) return false;
   const rr_audio_route_trunk_t *trunk=&doc->trunks[pair];
   /* A connected public interface cannot disappear without explicit
    * cable removal and user confirmation. */
   for(unsigned i=0;i<trunk->circuits;i++)
      if(trunk->channel[i].source[0] || trunk->channel[i].destination[0] ||
         trunk->channel[i].direction) {
         if(error && capacity) g_snprintf(error,capacity,
            "Disconnect IC interface circuits before converting this page");
         return false;
      }
   char definition[RR_COMPOUND_NAME_MAX];
   g_snprintf(definition,sizeof(definition),"page.%u",inside_page);
   for(unsigned i=0;i<doc->addon_count;i++) {
      const char *ref=rr_audio_route_compound_instance_definition(&doc->addons[i]);
      if(ref && !strcmp(ref,definition)) {
         if(error && capacity) g_snprintf(error,capacity,
            "IC instance %s still references %s; detach or remove it first",
            doc->addons[i].id,definition);
         return false;
      }
   }
   rr_compound_catalog_t *catalog=doc->compound_catalog[0] ?
      rr_compound_catalog_parse(doc->compound_catalog,error,capacity):NULL;
   if(doc->compound_catalog[0] && !catalog) return false;
   for(size_t d=0;catalog && d<rr_compound_catalog_definition_count(catalog);d++) {
      const char *id=rr_compound_catalog_definition_at(catalog,d);
      const rr_compound_graph_t *graph=rr_compound_catalog_graph(catalog,id);
      for(size_t n=0;graph && n<rr_compound_graph_node_count(graph);n++) {
         rr_compound_node_view_t node={0};
         if(rr_compound_graph_node_at(graph,n,&node) && node.compound &&
            node.definition_id && !strcmp(node.definition_id,definition)) {
            if(error && capacity) g_snprintf(error,capacity,
               "IC definition %s references %s; detach it first",id,definition);
            rr_compound_catalog_free(catalog);
            return false;
         }
      }
   }
   /* Once all dependencies are gone, retire page.N from the catalog too.
    * Otherwise the old IC remains in Add > Special as a ghost definition. */
   char *updated_catalog=NULL;
   if(catalog && rr_compound_catalog_graph(catalog,definition)) {
      /* This page's typed graph may only exist in the catalog. Removing
       * it would destroy the saved inside schematic, not convert it. */
      if(rr_compound_catalog_definition_has_contents(catalog,definition)) {
         if(error && capacity) g_snprintf(error,capacity,
            "IC %s still contains a private schematic; migrate it before "
            "converting this page",definition);
         rr_compound_catalog_free(catalog);
         return false;
      }
      if(!rr_compound_catalog_remove(catalog,definition)) {
         if(error && capacity)
            g_snprintf(error,capacity,"Cannot retire referenced IC definition %s",
               definition);
         rr_compound_catalog_free(catalog);
         return false;
      }
      updated_catalog=rr_compound_catalog_format(catalog);
      if(!updated_catalog) {
         rr_compound_catalog_free(catalog);
         return false;
      }
   }
   rr_compound_catalog_free(catalog);
   rr_audio_route_document_t *draft=g_memdup2(doc,sizeof(*doc));
   if(!draft) { rr_compound_catalog_text_free(updated_catalog); return false; }
   if(updated_catalog) {
      if(strlen(updated_catalog)>=sizeof(draft->compound_catalog)) {
         rr_compound_catalog_text_free(updated_catalog);
         g_free(draft);
         return false;
      }
      g_strlcpy(draft->compound_catalog,updated_catalog,
         sizeof(draft->compound_catalog));
   }
   rr_compound_catalog_text_free(updated_catalog);
   memmove(&draft->trunks[pair],&draft->trunks[pair+1],
      (draft->trunk_count-pair-1)*sizeof(draft->trunks[0]));
   memset(&draft->trunks[--draft->trunk_count],0,sizeof(draft->trunks[0]));
   char *serialized=rr_audio_route_document_format(draft);
   rr_audio_route_document_t *verified=serialized ?
      g_new0(rr_audio_route_document_t,1):NULL;
   bool ok=serialized && verified &&
      rr_audio_route_document_parse(serialized,verified,error,capacity);
   if(ok) *doc=*draft;
   else if(error && capacity && !*error)
      g_snprintf(error,capacity,"IC conversion failed validation; no changes made");
   g_free(verified);g_free(serialized);g_free(draft);
   return ok;
}
bool rr_audio_route_compound_shape_set(rr_audio_route_document_t *doc,
                                        unsigned index,unsigned shape) {
   if (!doc || index>=doc->trunk_count ||
       !doc->trunks[index].compound_page || shape>11) return false;
   doc->trunks[index].compound_shape=shape;
   return true;
}
bool rr_audio_route_compound_control_put(rr_audio_route_document_t *doc,
   unsigned index,const rr_audio_route_face_control_t *control) {
   if (!doc || index>=doc->trunk_count ||
       !doc->trunks[index].compound_page || !audio_compound_face_valid(control))
      return false;
   rr_audio_route_trunk_t *t=&doc->trunks[index];
   for (unsigned i=0;i<t->face_control_count;i++)
      if (!strcmp(t->face_controls[i].id,control->id)) {
         t->face_controls[i]=*control;return true;
      }
   if (t->face_control_count>=RR_AUDIO_ROUTE_COMPOUND_MAX_CONTROLS)
      return false;
   t->face_controls[t->face_control_count++]=*control;
   return true;
}
bool rr_audio_route_compound_control_remove(rr_audio_route_document_t *doc,
   unsigned index,const char *id) {
   if (!doc || index>=doc->trunk_count || !id ||
       !doc->trunks[index].compound_page) return false;
   rr_audio_route_trunk_t *t=&doc->trunks[index];
   for (unsigned i=0;i<t->face_control_count;i++)
      if (!strcmp(t->face_controls[i].id,id)) {
         memmove(&t->face_controls[i],&t->face_controls[i+1],
            (t->face_control_count-i-1)*sizeof(t->face_controls[0]));
         memset(&t->face_controls[--t->face_control_count],0,
            sizeof(t->face_controls[0]));
         return true;
      }
   return false;
}
bool rr_audio_route_compound_page(rr_audio_route_document_t *doc,
   unsigned parent_page,const char *name,
   const char *const *block_ids,size_t block_count,
   double x,double y,unsigned *child_page,unsigned *trunk_index,
   char *error,size_t error_capacity) {
   if (error && error_capacity) error[0]=0;
   if (!doc || !name || !*name ||
       !document_page_text_valid(name,sizeof(doc->pages[0].title)) ||
       !rr_audio_route_page_valid(doc,parent_page) ||
       (block_count && !block_ids) ||
       doc->page_count>=RR_AUDIO_ROUTE_MAX_PAGES ||
       doc->trunk_count>=RR_AUDIO_ROUTE_MAX_TRUNKS ||
       !isfinite(x) || !isfinite(y) || x<0. || y<0. ||
       x>99000. || y>99000.) return false;
   rr_audio_route_document_t *draft=g_memdup2(doc,sizeof(*doc));
   if (!draft) return false;
   unsigned child=0,pair=0;
   bool ok=rr_audio_route_page_add(draft,name,"",&child);
   /* Move existing placements, even for temporarily invisible blocks. */
   for (unsigned i=0;ok && i<draft->page_block_count;i++)
      if (draft->page_blocks[i].page_id==parent_page)
         draft->page_blocks[i].page_id=child;
   /* The view enumerates otherwise implicit Page 1 node IDs. */
   for (size_t i=0;ok && i<block_count;i++) {
      const char *id=block_ids[i];
      if (!id || !*id ||
          strlen(id)>=sizeof(draft->page_blocks[0].block_id)) {
         ok=false;break;
      }
      if (rr_audio_route_page_of(doc,id)==parent_page)
         ok=rr_audio_route_page_move(draft,id,child);
   }
   /* Existing trunk ends follow their nodes; keep an enclosing B on
    * its parent page so nesting cannot strand the outer interface. */
   for (unsigned i=0;ok && i<draft->trunk_count;i++)
      for (unsigned end=0;end<2;end++)
         if (draft->trunks[i].page[end]==parent_page &&
             !(end==1 && draft->trunks[i].compound_page==parent_page))
            draft->trunks[i].page[end]=child;
   if (ok) ok=rr_audio_route_trunk_add(draft,parent_page,x,y,&pair);
   if (ok) {
      rr_audio_route_trunk_t *t=&draft->trunks[pair];
      t->page[1]=child;t->x[1]=80.;t->y[1]=90.;
      t->compound_page=child;
   }
   char *serialized=ok?rr_audio_route_document_format(draft):NULL;
   rr_audio_route_document_t *verified=
      serialized?g_new0(rr_audio_route_document_t,1):NULL;
   ok=serialized && verified &&
      rr_audio_route_document_parse(serialized,verified,error,error_capacity);
   if (ok) {
      *doc=*draft;
      if (child_page) *child_page=child;
      if (trunk_index) *trunk_index=pair;
   } else if (error && error_capacity && !*error)
      g_snprintf(error,error_capacity,
         "Compound would exceed graph limits or strand an existing cable");
   g_free(verified);g_free(serialized);g_free(draft);
   return ok;
}
bool rr_audio_route_compound_unwrap_page_with_instances(
   rr_audio_route_document_t *doc,unsigned inside_page,
   bool remove_instances,char *error,size_t capacity) {
   if(error && capacity) *error=0;
   if(!doc) return false;
   if(!remove_instances)
      return rr_audio_route_compound_unwrap_page(doc,inside_page,error,capacity);
   rr_audio_route_ic_references_t refs={0};
   if(!rr_audio_route_compound_references(doc,inside_page,&refs,NULL,0)) {
      if(error && capacity)
         g_snprintf(error,capacity,"IC reference inventory failed");
      return false;
   }
   if(refs.nested_definitions || refs.interface_circuits) {
      if(error && capacity)
         g_snprintf(error,capacity,
            "Cannot remove %u nested definition references or %u connected "
            "interface circuits automatically",
            refs.nested_definitions,refs.interface_circuits);
      return false;
   }
   char definition[RR_COMPOUND_NAME_MAX];
   g_snprintf(definition,sizeof(definition),"page.%u",inside_page);
   rr_audio_route_document_t *draft=g_memdup2(doc,sizeof(*draft));
   if(!draft) return false;
   bool ok=true;
   for(unsigned i=0;i<draft->addon_count && ok;) {
      const char *ref=rr_audio_route_compound_instance_definition(&draft->addons[i]);
      if(!ref || strcmp(ref,definition)) { i++; continue; }
      char id[sizeof(draft->addons[0].id)];
      g_strlcpy(id,draft->addons[i].id,sizeof(id));
      /* Remove the saved page membership too, not only the addon and
       * its IC links: otherwise a ghost block survives the conversion. */
      for(unsigned p=0;p<draft->page_block_count;)
         if(!strcmp(draft->page_blocks[p].block_id,id)) {
            memmove(&draft->page_blocks[p],&draft->page_blocks[p+1],
               (draft->page_block_count-p-1)*sizeof(draft->page_blocks[0]));
            memset(&draft->page_blocks[--draft->page_block_count],0,
               sizeof(draft->page_blocks[0]));
         } else p++;
      ok=rr_audio_route_document_addon_remove(draft,id);
   }
   if(ok) ok=rr_audio_route_compound_unwrap_page(
      draft,inside_page,error,capacity);
   if(ok) *doc=*draft;
   else if(error && capacity && !*error)
      g_snprintf(error,capacity,"IC reverse conversion failed; no changes made");
   g_free(draft);
   return ok;
}
static bool rig_owns_block(const char *id, const char *alias) {
   if (!id || !alias || !*alias) {
      return false;
   }
   const size_t len = strlen(alias);
   return !g_ascii_strncasecmp(id, alias, len) && id[len] == '.';
}
bool rr_audio_route_document_remove_rig(rr_audio_route_document_t *doc,
                                        const char *uuid, const char *alias) {
   if (!doc || !uuid || !*uuid || !alias || !*alias) {
      return false;
   }
   rr_audio_route_document_t *next = g_memdup2(doc, sizeof(*doc));
   if (!next) {
      return false;
   }
   bool found = false;
   for (unsigned i = 0; i < next->rig_count;) {
      if (g_ascii_strcasecmp(next->rigs[i].uuid, uuid)) {
         i++;
         continue;
      }
      memmove(&next->rigs[i], &next->rigs[i + 1],
              (--next->rig_count - i) * sizeof(next->rigs[0]));
      memset(&next->rigs[next->rig_count], 0, sizeof(next->rigs[0]));
      found = true;
   }
   if (!found) {
      g_free(next);
      return false;
   }
   for (unsigned i = 0; i < next->rig_count; i++) {
      rr_audio_route_rig_t *rig = &next->rigs[i];
      if (!g_ascii_strcasecmp(rig->frequency_source_rig, uuid)) {
         rig->frequency_source_rig[0] = 0;
      }
      if (!g_ascii_strcasecmp(rig->mode_source_rig, uuid)) {
         rig->mode_source_rig[0] = 0;
      }
   }
   for (unsigned i = 0; i < next->tone_count; i++) {
      if (!g_ascii_strcasecmp(next->tones[i].source_rig, uuid)) {
         next->tones[i].source_rig[0] = 0;
      }
   }
   for (unsigned i = 0; i < next->sdr_count; i++) {
      rr_audio_route_sdr_t *slice = &next->sdrs[i];
      if (!g_ascii_strcasecmp(slice->frequency_source_rig, uuid)) {
         slice->frequency_source_rig[0] = 0;
      }
      if (!g_ascii_strcasecmp(slice->mode_source_rig, uuid)) {
         slice->mode_source_rig[0] = 0;
      }
   }
   for (unsigned i = 0; i < next->modem_count;) {
      if (g_ascii_strcasecmp(next->modems[i].rig_uuid, uuid)) {
         i++;
         continue;
      }
      memmove(&next->modems[i], &next->modems[i + 1],
              (--next->modem_count - i) * sizeof(next->modems[0]));
      memset(&next->modems[next->modem_count], 0, sizeof(next->modems[0]));
   }
   for (unsigned i = 0; i < next->sink_edge_count;) {
      if (g_ascii_strcasecmp(next->sink_edges[i].rig_uuid, uuid)) {
         i++;
         continue;
      }
      memmove(&next->sink_edges[i], &next->sink_edges[i + 1],
              (--next->sink_edge_count - i) * sizeof(next->sink_edges[0]));
   }
   for (unsigned i = 0; i < next->capture_edge_count;) {
      if (g_ascii_strcasecmp(next->capture_edges[i].rig_uuid, uuid)) {
         i++;
         continue;
      }
      memmove(&next->capture_edges[i], &next->capture_edges[i + 1],
              (--next->capture_edge_count - i) * sizeof(next->capture_edges[0]));
   }
   /* Rig-owned add-on faceplates cannot survive their owner as inactive
    * ghosts. Other user's IC definitions and unrelated add-ons are kept. */
   for(unsigned i=0;i<next->addon_count;) {
      const char *id=next->addons[i].id;
      const size_t n=strlen(uuid);
      if(!rig_owns_block(id,alias) &&
         (g_ascii_strncasecmp(id,uuid,n) || id[n]!='.')) {
         i++;continue;
      }
      memmove(&next->addons[i],&next->addons[i+1],
              (--next->addon_count-i)*sizeof(next->addons[0]));
      memset(&next->addons[next->addon_count],0,sizeof(next->addons[0]));
   }
   for (unsigned i = 0; i < next->page_block_count;) {
      const char *id=next->page_blocks[i].block_id;
      const size_t n=strlen(uuid);
      if (!rig_owns_block(id, alias) &&
          (g_ascii_strncasecmp(id,uuid,n) || id[n]!='.')) {
         i++;
         continue;
      }
      memmove(&next->page_blocks[i], &next->page_blocks[i + 1],
              (--next->page_block_count - i) * sizeof(next->page_blocks[0]));
   }
   /* Retirement must remove the actual UI alias namespace as well
    * as the immutable UUID namespace. The old UUID-only cleanup left
    * phantom rig1.* PCM cables in the serialized graph. */
   for(unsigned i=0;i<next->ic_link_count;) {
      rr_audio_route_ic_link_t *edge=&next->ic_links[i];
      const size_t length=strlen(uuid);
      const bool source=rig_owns_block(edge->source,alias) ||
          (!g_ascii_strncasecmp(edge->source,uuid,length) &&
           (edge->source[length]=='.' || !edge->source[length]));
      const bool target=rig_owns_block(edge->target,alias) ||
          (!g_ascii_strncasecmp(edge->target,uuid,length) &&
           (edge->target[length]=='.' || !edge->target[length]));
      if (!source && !target) {
         i++;
         continue;
      }
      memmove(edge,edge+1,(--next->ic_link_count-i)*sizeof(*edge));
      memset(&next->ic_links[next->ic_link_count],0,sizeof(next->ic_links[0]));
   }
   /* Completely remove dangling trunk cables, not a ghost wire with one
    * endpoint blank. Preserve unrelated circuits and compound boundaries. */
   for(unsigned i=0;i<next->trunk_count;i++) {
      rr_audio_route_trunk_t *trunk=&next->trunks[i];
      for(unsigned j=0;j<trunk->circuits;) {
         rr_audio_route_trunk_circuit_t *wire=&trunk->channel[j];
         if(!rig_owns_block(wire->source,alias) &&
            !rig_owns_block(wire->destination,alias)) {
            j++;
            continue;
         }
         memmove(wire,wire+1,(--trunk->circuits-j)*sizeof(*wire));
         memset(&trunk->channel[trunk->circuits],0,sizeof(trunk->channel[0]));
      }
   }
   char *encoded = rr_audio_route_document_format(next);
   bool valid = encoded != NULL;
   g_free(encoded);
   if (valid) {
      *doc = *next;
   }
   g_free(next);
   return valid;
}
rr_audio_route_rig_t *rr_audio_route_document_ensure(rr_audio_route_document_t *doc, const char *rig_uuid) {
   if (!doc || !document_uuid_valid(rig_uuid) || doc->rig_count > RR_AUDIO_ROUTE_MAX_RIGS) {
      return NULL;
   }
   for (unsigned i = 0; i < doc->rig_count; i++) {
      if (!g_ascii_strcasecmp(doc->rigs[i].uuid, rig_uuid)) {
         return &doc->rigs[i];
      }
   }
   if (doc->rig_count == RR_AUDIO_ROUTE_MAX_RIGS) {
      return NULL;
   }
   rr_audio_route_rig_t *rig = &doc->rigs[doc->rig_count++];
   memset(rig, 0, sizeof(*rig));
   g_strlcpy(rig->uuid, rig_uuid, sizeof(rig->uuid));
   /* New blocks never inherit signal cables from document defaults. */
   rig->state = disconnected_rig_state();
   rig->rtp_enabled = true;
   rig->state.ptt_control_enabled = doc->defaults.ptt_control_enabled;
   rig->state.modem_input_enabled = doc->defaults.modem_input_enabled;
   return rig;
}
/* A new rig joins the existing routing page by default; users may move
 * its connected blocks to another page later. These are the same 15
 * stable slot names as the SrvRouting editor; slots 1 and 13 are legacy hidden device connectors.
 * The initial *signal* routes come from the document defaults and remain
 * independent of every other rig. Physical soundcard ports are never
 * auto-connected merely because a backend was added. */
bool rr_audio_route_document_provision_rig_on_page(rr_audio_route_document_t *doc, const char *rig_uuid, const char *alias, unsigned requested_page, unsigned *page_id) {
   if (!doc || !document_uuid_valid(rig_uuid) || !alias || !*alias || strlen(alias) >= 64)
      return false;
   for (const unsigned char *p = (const unsigned char *)alias; *p; p++) {
      if (!g_ascii_isalnum(*p) && *p != '_' && *p != '-')
         return false;
   }
   for (unsigned i = 0; i < doc->rig_count; i++) {
      if (!g_ascii_strcasecmp(doc->rigs[i].uuid, rig_uuid)) {
         if (page_id) {
            char id[128];
            g_snprintf(id, sizeof(id), "%s.backend", alias);
            *page_id = rr_audio_route_page_of(doc, id);
         }
         return true;
      }
   }
   if (doc->rig_count >= RR_AUDIO_ROUTE_MAX_RIGS || !doc->page_count || !rr_audio_route_page_valid(doc, requested_page))
      return false;
   static const struct { const char *name; double x, y; } slots[RR_AUDIO_ROUTE_RIG_BLOCKS] = {
      {"backend", 390., 290.},
      {"mix.rx.hq", 390., 40.},
      {"resample.rx.lq", 740., 40.},
      {"mix.rx.lq", 1090., 40.},
      {"gain.codec", 1440., 40.},
      {"transport.rx", 1790., 40.},
      {"gain.modem", 1440., 290.},
      {"modem.audio", 1790., 290.},
      {"transport.tx", 40., 560.},
      {"mix.tx.lq", 390., 560.},
      {"resample.tx.hq", 740., 560.},
      {"mix.tx.hq", 1090., 560.}
   };
   /* Build a candidate, then publish only after all placements and the
    * routing serializer validate. Never leave a half-provisioned rig. */
   rr_audio_route_document_t *candidate = g_memdup2(doc, sizeof(*doc));
   if (!candidate)
      return false;
   /* A rig is a logical graph resource, not a page. Add it to the
    * existing default page and let the operator move its connected chain
    * to another page later if desired. Offset each new chain vertically
    * so it doesn't obscure any existing rig. */
   const unsigned page = requested_page;
   const double offset_y = 650. * candidate->rig_count;
   bool ok = true;
   rr_audio_route_rig_t *rig = rr_audio_route_document_ensure(candidate, rig_uuid);
   ok = ok && rig != NULL;
   if (ok) {
      /* These are real, visible graph cables, not legacy PCM fallbacks.
       * Provision the receive chain through its network encoder and the
       * decoded network TX chain through its HQ mixer. Neither cable owns
       * a physical capture/playback device or grants PTT authorization.
       * A user-selected sound card is attached separately by explicit
       * capture/sink edges in the same revisioned graph. */
      rig->state.remote_rx = true;
      rig->state.tx_playback = true;
      /* Default rig talkback is audible to all RX subscribers. This is an
       * explicit, visible TX transport -> RX encoder cable in the saved
       * graph, not an implicit loopback. Operators may remove the cable;
       * individual listeners can separately mute their own talkback. */
      rig->state.talkback_to_codec = true;
      for (unsigned i = 0; i < RR_AUDIO_ROUTE_RIG_BLOCKS && ok; i++) {
         char block_id[128];
         int written = g_snprintf(block_id, sizeof(block_id), "%s.%s", alias, slots[i].name);
         rig->placed[i] = true;
         rig->x[i] = slots[i].x;
         rig->y[i] = slots[i].y + offset_y;
         ok = written > 0 && written < (int)sizeof(block_id) && rr_audio_route_page_move(candidate, block_id, page);
      }
   }
   if (ok) {
      char *formatted = rr_audio_route_document_format(candidate);
      ok = formatted != NULL;
      g_free(formatted);
   }
   if (ok) {
      *doc = *candidate;
      if (page_id)
         *page_id = page;
   }
   g_free(candidate);
   return ok;
}
bool rr_audio_route_document_add_virtual_sound(rr_audio_route_document_t *doc, const char *host,
                                               unsigned *slot, unsigned *capture_index) {
   if (!doc || !host || (strcmp(host, "rrserver") && strcmp(host, "rrclient")) ||
       doc->capture_count >= RR_AUDIO_ROUTE_MAX_CAPTURES || doc->sink_count >= RR_AUDIO_ROUTE_MAX_SINKS)
      return false;
   bool used[RR_AUDIO_ROUTE_MAX_VIRTUAL_DEVICES] = {0};
   for (unsigned i = 0; i < doc->capture_count; i++)
      if (doc->captures[i].virtual_slot > 0 && doc->captures[i].virtual_slot <= RR_AUDIO_ROUTE_MAX_VIRTUAL_DEVICES)
         used[doc->captures[i].virtual_slot - 1u] = true;
   unsigned free_slot = 0;
   while (free_slot < RR_AUDIO_ROUTE_MAX_VIRTUAL_DEVICES && used[free_slot])
      free_slot++;
   if (free_slot == RR_AUDIO_ROUTE_MAX_VIRTUAL_DEVICES)
      return false;
   rr_audio_route_document_t *next = g_memdup2(doc, sizeof(*doc));
   if (!next)
      return false;
   const unsigned c = next->capture_count++, s = next->sink_count++;
   rr_audio_route_capture_node_t *mic = &next->captures[c];
   rr_audio_route_sink_node_t *speaker = &next->sinks[s];
   *mic = (rr_audio_route_capture_node_t){.virtual_slot = free_slot + 1u, .sink_ref = s + 1u,
                                           .sample_rate_hz = 48000, .channels = 2,
                                           .x = 60. + c * 380., .y = 1050. + c * 220.};
   *speaker = (rr_audio_route_sink_node_t){.sample_rate_hz = 48000, .channels = 2,
                                            .x = mic->x, .y = mic->y};
   g_snprintf(mic->name, sizeof(mic->name), "pulse:%s-dsp%u-tx.monitor", host, free_slot);
   g_snprintf(speaker->name, sizeof(speaker->name), "pulse:%s-dsp%u-rx-internal", host, free_slot);
   char *saved = rr_audio_route_document_format(next);
   const bool ok = saved != NULL;
   g_free(saved);
   if (ok) {
      *doc = *next;
      if (slot)
         *slot = free_slot;
      if (capture_index)
         *capture_index = c;
   }
   g_free(next);
   return ok;
}
rr_audio_route_state_t rr_audio_route_document_state(const rr_audio_route_document_t *doc, const char *rig_uuid) {
   if (!doc)
      return disconnected_rig_state();
   if (rig_uuid && *rig_uuid) {
      for (unsigned i = 0; i < doc->rig_count; i++)
         if (!g_ascii_strcasecmp(doc->rigs[i].uuid, rig_uuid))
            return doc->rigs[i].state;
      /* An unconfigured rig has no audio links, even if old document
       * defaults still contain enabled routes. */
      rr_audio_route_state_t safe = disconnected_rig_state();
      safe.ptt_control_enabled = doc->defaults.ptt_control_enabled;
      return safe;
   }
   return doc->defaults;
}
static bool document_device_valid(const char *device);
/* Physical endpoints and cables are explicit graph objects. Unlike a
 * per-rig sink override, these may be shared by multiple rigs. */
static bool document_sink_node_valid(const rr_audio_route_sink_node_t *node) {
   return node && document_device_valid(node->name) && *node->name && (node->sample_rate_hz == 44100 || node->sample_rate_hz == 48000 || node->sample_rate_hz == 96000) &&
          (node->channels == 2 || node->channels == 4 || node->channels == 6 || node->channels == 8) && isfinite(node->x) && isfinite(node->y) &&
          node->x >= 0 && node->x <= 100000 && node->y >= 0 && node->y <= 100000;
}
static bool document_sink_edge_valid(const rr_audio_route_document_t *doc, const rr_audio_route_sink_edge_t *edge) {
   return doc && edge && document_uuid_valid(edge->rig_uuid) && edge->source_channel < 2 && edge->sink_index < doc->sink_count &&
          edge->sink_channel < doc->sinks[edge->sink_index].channels && edge->gain_percent <= 200;
}
static bool document_capture_node_valid(const rr_audio_route_document_t *doc, const rr_audio_route_capture_node_t *node) {
   if (!doc || !node)
      return false;
   if (g_str_has_prefix(node->name, "testgen:")) {
      rr_testgen_kind_t kind;
      if (!rr_testgen_source_parse(node->name, &kind) ||
          node->sink_ref || node->virtual_slot ||
          (node->channels != 1 && node->channels != 2) ||
          (node->sample_rate_hz != 16000 &&
           node->sample_rate_hz != 44100 &&
           node->sample_rate_hz != 48000)) return false;
      if (node->generator_configured) {
         rr_testgen_t generator;
         const double *p = node->generator_params;
         if (!rr_testgen_init(&generator, kind, node->sample_rate_hz, node->channels) ||
             !rr_testgen_configure(&generator, p[0], p[1], p[2], p[3], p[4])) {
            return false;
         }
      }
   } else if (node->generator_configured) {
      return false;
   }
   if (node->virtual_slot) {
      if (node->virtual_slot > RR_AUDIO_ROUTE_MAX_VIRTUAL_DEVICES || !node->sink_ref || node->sink_ref > doc->sink_count ||
          node->channels != 2 || node->sample_rate_hz != 48000)
         return false;
      /* This flag creates host-owned Pulse modules; never permit a saved
       * graph to designate arbitrary physical hardware as virtual. */
      bool names_ok = false;
      for (unsigned host = 0; host < 2; host++) {
         const char *owner = host ? "rrclient" : "rrserver";
         char input[96], output[96];
         g_snprintf(input, sizeof(input), "pulse:%s-dsp%u-tx.monitor", owner, node->virtual_slot - 1u);
         g_snprintf(output, sizeof(output), "pulse:%s-dsp%u-rx-internal", owner, node->virtual_slot - 1u);
         const rr_audio_route_sink_node_t *sink = &doc->sinks[node->sink_ref - 1u];
         if (!strcmp(node->name, input) && !strcmp(sink->name, output) &&
             sink->channels == 2 && sink->sample_rate_hz == 48000)
            names_ok = true;
      }
      if (!names_ok)
         return false;
   }
   return doc && node &&
          ((node->channels == 0 && !node->name[0] && !node->sample_rate_hz) ||
           (document_device_valid(node->name) && *node->name &&
            (node->sample_rate_hz == 44100 || node->sample_rate_hz == 48000 || node->sample_rate_hz == 96000 ||
             (node->sample_rate_hz == 16000 && g_str_has_prefix(node->name, "testgen:"))) &&
            (node->channels == 1 || node->channels == 2))) &&
          (!node->sink_ref || node->sink_ref <= doc->sink_count) && (node->channels != 0 || node->sink_ref != 0) && isfinite(node->x) && isfinite(node->y) &&
          node->x >= 0 && node->x <= 100000 && node->y >= 0 && node->y <= 100000;
}
static bool document_capture_edge_valid(const rr_audio_route_document_t *doc, const rr_audio_route_capture_edge_t *edge) {
   return doc && edge && edge->capture_index < doc->capture_count && edge->source_channel < doc->captures[edge->capture_index].channels &&
          edge->target_channel < 2 && edge->gain_percent <= 200 && document_uuid_valid(edge->rig_uuid);
}
static bool document_modem_name_valid(const char *name) {
   if (!name || !*name || strlen(name) >= 96 || !g_utf8_validate(name, -1, NULL)) {
      return false;
   }
   for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
      if (*p < 32 || *p == 127) {
         return false;
      }
   }
   return true;
}
static bool document_sdr_name_valid(const char *name) {
   if (!name || !*name || strlen(name) >= 64) {
      return false;
   }
   for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
      if (!g_ascii_isalnum(*p) && *p != '_' && *p != '-' && *p != '.') {
         return false;
      }
   }
   return strstr(name, ".slice") != NULL;
}
rr_audio_route_sdr_t *rr_audio_route_document_sdr(rr_audio_route_document_t *doc, const char *name, bool create) {
   if (!doc || !document_sdr_name_valid(name) || doc->sdr_count > RR_AUDIO_ROUTE_MAX_SDR_SLICES) {
      return NULL;
   }
   for (unsigned i = 0; i < doc->sdr_count; i++) {
      if (!strcmp(doc->sdrs[i].name, name)) {
         return &doc->sdrs[i];
      }
   }
   if (!create || doc->sdr_count == RR_AUDIO_ROUTE_MAX_SDR_SLICES) {
      return NULL;
   }
   rr_audio_route_sdr_t *row = &doc->sdrs[doc->sdr_count++];
   memset(row, 0, sizeof(*row));
   g_strlcpy(row->name, name, sizeof(row->name));
   for (unsigned i = 0; i < 3; i++) {
      row->edges[i] = true;
   }
   return row;
}
bool rr_audio_route_document_sdr_edge(const rr_audio_route_document_t *doc, const char *name, unsigned edge) {
   if (edge >= 3) {
      return false;
   }
   if (doc && name) {
      for (unsigned i = 0; i < doc->sdr_count; i++) {
         if (!strcmp(doc->sdrs[i].name, name)) {
            return doc->sdrs[i].edges[edge];
         }
      }
   }
   return true; /* no override: complete default RX chain */
}
rr_audio_route_modem_t *rr_audio_route_document_modem(rr_audio_route_document_t *doc, const char *rig_uuid, const char *name, bool create) {
   if (!doc || !document_uuid_valid(rig_uuid) || !document_modem_name_valid(name) || doc->modem_count > RR_AUDIO_ROUTE_MAX_MODEMS) {
      return NULL;
   }
   for (unsigned i = 0; i < doc->modem_count; i++) {
      rr_audio_route_modem_t *modem = &doc->modems[i];
      if (!g_ascii_strcasecmp(modem->rig_uuid, rig_uuid) && !strcmp(modem->name, name)) {
         return modem;
      }
   }
   if (!create || doc->modem_count == RR_AUDIO_ROUTE_MAX_MODEMS) {
      return NULL;
   }
   rr_audio_route_modem_t *modem = &doc->modems[doc->modem_count++];
   memset(modem, 0, sizeof(*modem));
   g_strlcpy(modem->rig_uuid, rig_uuid, sizeof(modem->rig_uuid));
   g_strlcpy(modem->name, name, sizeof(modem->name));
   /* Creating a decoder never synthesizes PCM links. */
   modem->network = false;
   modem->playback = false;
   modem->hq_input = false;
   return modem;
}
void rr_audio_route_document_modem_state(const rr_audio_route_document_t *doc, const char *rig_uuid, const char *name, bool *network, bool *playback) {
   bool to_network = false, to_playback = false;
   if (doc && rig_uuid && name) {
      for (unsigned i = 0; i < doc->modem_count; i++) {
         const rr_audio_route_modem_t *modem = &doc->modems[i];
         if (!g_ascii_strcasecmp(modem->rig_uuid, rig_uuid) && !strcmp(modem->name, name)) {
            /* Inherited routing state does not constitute an explicit cable. */
            if (!modem->inherit_routing) {
               to_network = modem->network;
               to_playback = modem->playback;
            }
            break;
         }
      }
   }
   if (network)
      *network = to_network;
   if (playback)
      *playback = to_playback;
}
bool rr_audio_route_document_modem_hq_input(const rr_audio_route_document_t *doc, const char *rig_uuid, const char *name) {
   if (doc && rig_uuid && name) {
      for (unsigned i = 0; i < doc->modem_count; i++) {
         const rr_audio_route_modem_t *m = &doc->modems[i];
         if (!g_ascii_strcasecmp(m->rig_uuid, rig_uuid) && !strcmp(m->name, name)) {
            return m->hq_input;
         }
      }
   }
   return false; /* No modem block means no input cable. */
}
static bool document_state_valid(const rr_audio_route_state_t *state) {
   return state && state->remote_gain_percent <= 200 && state->serial_gain_percent <= 200;
}
static bool document_endpoint_valid(const char *device) {
   if (!device || strlen(device) > 255 || !g_utf8_validate(device, -1, NULL)) {
      return false;
   }
   for (const unsigned char *p = (const unsigned char *)device; *p; p++) {
      if (*p < 32 || *p == 127) {
         return false;
      }
   }
   return true;
}
static bool document_device_valid(const char *device) {
   return document_endpoint_valid(device) && strcmp(device,"none");
}
static bool document_read_endpoint(GKeyFile *kf, const char *group, const char *key, char dest[256]) {
   if (!g_key_file_has_key(kf,group,key,NULL)) {
      dest[0]=0;
      return true;
   }
   gchar *value=g_key_file_get_string(kf,group,key,NULL);
   bool valid=document_endpoint_valid(value);
   if (valid) g_strlcpy(dest,value,256);
   g_free(value);
   return valid;
}
static bool document_read_device(GKeyFile *kf, const char *group, const char *key, char dest[256]) {
   if (!g_key_file_has_key(kf, group, key, NULL)) {
      dest[0] = 0;
      return true;
   }
   gchar *value = g_key_file_get_string(kf, group, key, NULL);
   bool valid = document_device_valid(value);
   if (valid) {
      g_strlcpy(dest, value, 256);
   }
   g_free(value);
   return valid;
}
static bool document_keys_valid(GKeyFile *kf, const char *group, bool root) {
   static const char *allowed[] = {"rig_rx_remote_rx",     "rig_rx_serial_rx",    "capture_to_rx",     "tx_playback",           "remote_gain_percent",
                                   "serial_gain_percent",  "capture_device",      "capture_channel",   "playback_device",       "playback_to_device",
                                   "source_endpoint", "sink_endpoint",
                                   "modem_input_enabled",  "ptt_control_enabled", "playback_channels", "playback_left_channel", "playback_right_channel",
                                   "talkback_to_codec",    "talkback_to_serial",  "capture_monitor",   "aux_to_transport",      "aux_to_playback",
                                   "frequency_source_rig", "mode_source_rig", "key_source", "rtp_enabled"};
   GError *error = NULL;
   gsize count = 0;
   gchar **keys = g_key_file_get_keys(kf, group, &count, &error);
   if (error) {
      g_clear_error(&error);
      return false;
   }
   bool valid = true;
   for (gsize i = 0; i < count; i++) {
      bool known = root && (!strcmp(keys[i], "version") || !strcmp(keys[i], "next-page-id") ||
                            !strcmp(keys[i], "compound-catalog"));
      for (unsigned k = 0; k < G_N_ELEMENTS(allowed); k++) {
         if (!strcmp(keys[i], allowed[k])) {
            known = true;
            break;
         }
      }
      if (!root && strlen(keys[i]) >= 2 && (keys[i][0] == 'x' || keys[i][0] == 'y')) {
         char *end = NULL;
         unsigned long n = strtoul(keys[i] + 1, &end, 10);
         if (end != keys[i] + 1 && !*end && n < RR_AUDIO_ROUTE_RIG_BLOCKS) {
            known = true;
         }
      }
      if (!known) {
         valid = false;
         break;
      }
   }
   g_strfreev(keys);
   return valid;
}
static bool document_group_keys(GKeyFile *file, const char *group, const char *const *allowed, size_t required) {
   GError *error = NULL;
   gsize count = 0;
   gchar **keys = g_key_file_get_keys(file, group, &count, &error);
   bool valid = !error && count == required;
   for (gsize i = 0; i < count && valid; i++) {
      bool found = false;
      for (size_t j = 0; j < required; j++) {
         if (!strcmp(keys[i], allowed[j])) {
            found = true;
            break;
         }
      }
      if (!found) {
         valid = false;
      }
   }
   g_clear_error(&error);
   g_strfreev(keys);
   return valid;
}
static bool document_group_index(const char *group, const char *prefix, unsigned max, unsigned *out) {
   if (!g_str_has_prefix(group, prefix)) {
      return false;
   }
   const char *digits = group + strlen(prefix);
   if (!*digits || (*digits == '0' && digits[1])) {
      return false;
   }
   for (const char *p = digits; *p; p++) {
      if (!g_ascii_isdigit(*p)) {
         return false;
      }
   }
   char *end = NULL;
   guint64 index = g_ascii_strtoull(digits, &end, 10);
   if (!end || *end || index >= max) {
      return false;
   }
   *out = (unsigned)index;
   return true;
}
static bool document_read_state(GKeyFile *file, const char *group, rr_audio_route_state_t *state) {
   static const char *bools[] = {"rig_rx_remote_rx",  "rig_rx_serial_rx",   "capture_to_rx",  "tx_playback",
                                 "talkback_to_codec", "talkback_to_serial", "capture_monitor"};
   static const char *gains[] = {"remote_gain_percent", "serial_gain_percent"};
   GError *e = NULL;
   gboolean values[G_N_ELEMENTS(bools)];
   int levels[G_N_ELEMENTS(gains)];
   for (unsigned i = 0; i < G_N_ELEMENTS(bools); i++) {
      values[i] = g_key_file_get_boolean(file, group, bools[i], &e);
      if (e) {
         g_clear_error(&e);
         return false;
      }
   }
   for (unsigned i = 0; i < G_N_ELEMENTS(gains); i++) {
      levels[i] = g_key_file_get_integer(file, group, gains[i], &e);
      if (e || levels[i] < 0 || levels[i] > 200) {
         g_clear_error(&e);
         return false;
      }
   }
   bool aux_to_transport = false;
   if (g_key_file_has_key(file, group, "aux_to_transport", NULL)) {
      aux_to_transport = g_key_file_get_boolean(file, group, "aux_to_transport", &e);
      if (e) {
         g_clear_error(&e);
         return false;
      }
   }
   bool aux_to_playback = false;
   if (g_key_file_has_key(file, group, "aux_to_playback", NULL)) {
      aux_to_playback = g_key_file_get_boolean(file, group, "aux_to_playback", &e);
      if (e) {
         g_clear_error(&e);
         return false;
      }
   }
   bool playback_to_device = true;
   if (g_key_file_has_key(file, group, "playback_to_device", NULL)) {
      playback_to_device = g_key_file_get_boolean(file, group, "playback_to_device", &e);
      if (e) {
         g_clear_error(&e);
         return false;
      }
   }
   bool modem_input_enabled = false;
   if (g_key_file_has_key(file, group, "modem_input_enabled", NULL)) {
      modem_input_enabled = g_key_file_get_boolean(file, group, "modem_input_enabled", &e);
      if (e) {
         g_clear_error(&e);
         return false;
      }
   }
   bool ptt_control_enabled = true;
   if (g_key_file_has_key(file, group, "ptt_control_enabled", NULL)) {
      ptt_control_enabled = g_key_file_get_boolean(file, group, "ptt_control_enabled", &e);
      if (e) {
         g_clear_error(&e);
         return false;
      }
   }
   *state = (rr_audio_route_state_t){.remote_rx = values[0],
                                     .serial_rx = values[1],
                                     .capture_to_rx = values[2],
                                     .tx_playback = values[3],
                                     .talkback_to_codec = values[4],
                                     .talkback_to_serial = values[5],
                                     .capture_monitor = values[6],
                                     .aux_to_transport = aux_to_transport,
                                     .aux_to_playback = aux_to_playback,
                                     .playback_to_device = playback_to_device,
                                     .modem_input_enabled = modem_input_enabled,
                                     .ptt_control_enabled = ptt_control_enabled,
                                     .remote_gain_percent = (unsigned)levels[0],
                                     .serial_gain_percent = (unsigned)levels[1]};
   return true;
}
static void document_write_state(GKeyFile *file, const char *group, const rr_audio_route_state_t *state) {
   g_key_file_set_boolean(file, group, "rig_rx_remote_rx", state->remote_rx);
   g_key_file_set_boolean(file, group, "rig_rx_serial_rx", state->serial_rx);
   g_key_file_set_boolean(file, group, "capture_to_rx", state->capture_to_rx);
   g_key_file_set_boolean(file, group, "tx_playback", state->tx_playback);
   g_key_file_set_boolean(file, group, "playback_to_device", state->playback_to_device);
   g_key_file_set_boolean(file, group, "modem_input_enabled", state->modem_input_enabled);
   g_key_file_set_boolean(file, group, "ptt_control_enabled", state->ptt_control_enabled);
   g_key_file_set_boolean(file, group, "talkback_to_codec", state->talkback_to_codec);
   g_key_file_set_boolean(file, group, "talkback_to_serial", state->talkback_to_serial);
   g_key_file_set_boolean(file, group, "capture_monitor", state->capture_monitor);
   g_key_file_set_boolean(file, group, "aux_to_transport", state->aux_to_transport);
   g_key_file_set_boolean(file, group, "aux_to_playback", state->aux_to_playback);
   g_key_file_set_integer(file, group, "remote_gain_percent", (int)state->remote_gain_percent);
   g_key_file_set_integer(file, group, "serial_gain_percent", (int)state->serial_gain_percent);
}
/* Control graph loops cannot be clocked safely. Each numeric/enum input
 * has at most one upstream driver, and edges are directional. */
static bool document_vfo_controls_acyclic(const rr_audio_route_document_t *doc) {
   if (!doc || doc->rig_count > RR_AUDIO_ROUTE_MAX_RIGS) {
      return false;
   }
   for (unsigned part = 0; part < 2; part++) {
      for (unsigned start = 0; start < doc->rig_count; start++) {
         const rr_audio_route_rig_t *current = &doc->rigs[start];
         for (unsigned depth = 0; depth <= doc->rig_count; depth++) {
            const char *source = part ? current->mode_source_rig : current->frequency_source_rig;
            if (!*source) {
               break;
            }
            const rr_audio_route_rig_t *next = NULL;
            for (unsigned j = 0; j < doc->rig_count; j++) {
               if (!strcmp(doc->rigs[j].uuid, source)) {
                  next = &doc->rigs[j];
                  break;
               }
            }
            if (!next) {
               break;
            } /* external live rig with no override */
            if (!strcmp(next->uuid, doc->rigs[start].uuid) || depth == doc->rig_count) {
               return false;
            }
            current = next;
         }
      }
   }
   return true;
}
char *rr_audio_route_document_format(const rr_audio_route_document_t *doc) {
   if (!doc || doc->rig_count > RR_AUDIO_ROUTE_MAX_RIGS || !document_state_valid(&doc->defaults) || !document_vfo_controls_acyclic(doc)) {
      return NULL;
   }
   GKeyFile *kf = g_key_file_new();
   g_key_file_set_integer(kf, "audio-routing", "version", 7);
   document_write_state(kf, "audio-routing", &doc->defaults);
   if (doc->page_count < 1 || doc->page_count > RR_AUDIO_ROUTE_MAX_PAGES || doc->page_block_count > RR_AUDIO_ROUTE_MAX_PAGE_BLOCKS) {
      g_key_file_unref(kf);
      return NULL;
   }
   g_key_file_set_integer(kf, "audio-routing", "next-page-id", (gint)doc->next_page_id);
   for (unsigned i = 0; i < doc->page_count; i++) {
      const rr_audio_route_page_t *page = &doc->pages[i];
      if (!page->id || page->type > RR_AUDIO_PAGE_LV2 ||
          (page->id == 1 && page->type != RR_AUDIO_PAGE_ROUTING) ||
          !document_page_text_valid(page->title, 80) || !document_page_text_valid(page->description, 256)) {
         g_key_file_unref(kf);
         return NULL;
      }
      char group[40];
      g_snprintf(group, sizeof(group), "page.%u", page->id);
      g_key_file_set_string(kf, group, "title", page->title);
      g_key_file_set_string(kf, group, "description", page->description);
      if (page->type != RR_AUDIO_PAGE_ROUTING)
         g_key_file_set_integer(kf, group, "type", (int)page->type);
   }
   if (doc->trunk_count > RR_AUDIO_ROUTE_MAX_TRUNKS) {
      g_key_file_unref(kf);
      return NULL;
   }
   for (unsigned i = 0; i < doc->trunk_count; i++) {
      const rr_audio_route_trunk_t *t = &doc->trunks[i];
      if (!*t->id || !memchr(t->label, 0, sizeof(t->label)) || !audio_trunk_label_valid(t->label) ||
          t->circuits > RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS || !rr_audio_route_page_valid(doc, t->page[0]) ||
          !rr_audio_route_page_valid(doc, t->page[1]) ||
          (t->compound_page && (t->compound_page!=t->page[1] ||
             t->page[0]==t->page[1] || t->compound_shape>11)) ||
          t->face_control_count>RR_AUDIO_ROUTE_COMPOUND_MAX_CONTROLS ||
          (!t->compound_page && t->face_control_count) ||
           t->switch_mode > 2u || (t->switch_mode && t->compound_page) ||
           (t->switch_selected > RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS ||
            (t->switch_mode && t->switch_selected > t->circuits)) ||
           (t->switch_cv_source[0] && (!t->switch_mode ||
              t->switch_cv_face>1u ||
              !memchr(t->switch_cv_source,0,sizeof(t->switch_cv_source)))) ||
           (t->switch_rate_hz && t->switch_rate_hz!=16000u &&
              t->switch_rate_hz!=44100u && t->switch_rate_hz!=48000u) ||
           (t->switch_mode && t->switch_common_face>1u) ||
           (t->switch_common_node[0] &&
              (!t->switch_mode ||
               !memchr(t->switch_common_node,0,sizeof(t->switch_common_node))))) {
         g_key_file_unref(kf);
         return NULL;
      }
      char group[48];
      g_snprintf(group, sizeof(group), "trunk.%u", i);
      g_key_file_set_string(kf, group, "id", t->id);
      g_key_file_set_string(kf, group, "label", t->label);
      if (t->switch_mode) {
         g_key_file_set_integer(kf, group, "switch_mode", (int)t->switch_mode);
         g_key_file_set_integer(kf, group, "switch_selected", (int)t->switch_selected);
         if(t->switch_cv_source[0]) {
            g_key_file_set_string(kf,group,"switch_cv_source",t->switch_cv_source);
            g_key_file_set_integer(kf,group,"switch_cv_pin",(gint)t->switch_cv_pin);
            g_key_file_set_integer(kf,group,"switch_cv_face",(gint)t->switch_cv_face);
         }
         if(t->switch_rate_hz)
            g_key_file_set_integer(kf,group,"switch_rate_hz",(gint)t->switch_rate_hz);
         g_key_file_set_integer(kf,group,"switch_common_face",
                                (gint)t->switch_common_face);
         if(t->switch_common_node[0]) {
            g_key_file_set_string(kf,group,"switch_common_node",
                                  t->switch_common_node);
            g_key_file_set_integer(kf,group,"switch_common_pin",
                                   (gint)t->switch_common_pin);
         }
      }
      if (t->compound_page) {
         g_key_file_set_integer(kf,group,"compound_page",(gint)t->compound_page);
         g_key_file_set_integer(kf,group,"compound_shape",(gint)t->compound_shape);
      }
      for (unsigned end = 0; end < 2; end++) {
         char key[24];
         g_snprintf(key, sizeof(key), "page%u", end);
         g_key_file_set_integer(kf, group, key, (int)t->page[end]);
         g_snprintf(key, sizeof(key), "x%u", end);
         g_key_file_set_double(kf, group, key, t->x[end]);
         g_snprintf(key, sizeof(key), "y%u", end);
         g_key_file_set_double(kf, group, key, t->y[end]);
      }
      for (unsigned k=0;k<t->face_control_count;k++) {
         const rr_audio_route_face_control_t *ctl=&t->face_controls[k];
         if (!t->compound_page || !audio_compound_face_valid(ctl)) {
            g_key_file_unref(kf);return NULL;
         }
         for (unsigned j=0;j<k;j++)
            if (!strcmp(ctl->id,t->face_controls[j].id)) {
               g_key_file_unref(kf);return NULL;
            }
         char face_group[64];
         g_snprintf(face_group,sizeof(face_group),"trunk-face.%u.%u",i,k);
         g_key_file_set_string(kf,face_group,"id",ctl->id);
         g_key_file_set_string(kf,face_group,"label",ctl->label);
         g_key_file_set_integer(kf,face_group,"kind",(gint)ctl->kind);
         g_key_file_set_double(kf,face_group,"x",ctl->x);
         g_key_file_set_double(kf,face_group,"y",ctl->y);
      }
      for (unsigned k = 0; k < t->circuits; k++) {
         const rr_audio_route_trunk_circuit_t *ch = &t->channel[k];
         g_snprintf(group, sizeof(group), "trunk-wire.%u.%u", i, k);
         g_key_file_set_integer(kf, group, "type", (int)ch->type);
         g_key_file_set_integer(kf, group, "role", (int)ch->role);
         g_key_file_set_integer(kf, group, "direction", (int)ch->direction);
         g_key_file_set_string(kf, group, "source", ch->source);
         g_key_file_set_string(kf, group, "destination", ch->destination);
         g_key_file_set_integer(kf, group, "source_pin", (int)ch->source_pin);
         g_key_file_set_integer(kf, group, "destination_pin", (int)ch->destination_pin);
      }
   }
   for (unsigned i = 0; i < doc->page_block_count; i++) {
      const rr_audio_route_page_block_t *p = &doc->page_blocks[i];
      if (!*p->block_id || !rr_audio_route_page_valid(doc, p->page_id)) {
         g_key_file_unref(kf);
         return NULL;
      }
      char group[40];
      g_snprintf(group, sizeof(group), "placement.%u", i);
      g_key_file_set_string(kf, group, "block", p->block_id);
      g_key_file_set_integer(kf, group, "page", (gint)p->page_id);
   }
   bool valid = true;
   for (unsigned i = 0; i < doc->rig_count && valid; i++) {
      const rr_audio_route_rig_t *rig = &doc->rigs[i];
      if (!document_uuid_valid(rig->uuid) || !document_state_valid(&rig->state)) {
         valid = false;
         break;
      }
      char group[80];
      g_snprintf(group, sizeof(group), "rig.%s", rig->uuid);
      document_write_state(kf, group, &rig->state);
      g_key_file_set_boolean(kf, group, "rtp_enabled", rig->rtp_enabled);
      if (!document_device_valid(rig->capture_device) || !document_device_valid(rig->playback_device) ||
          !document_endpoint_valid(rig->source_endpoint) || !document_endpoint_valid(rig->sink_endpoint)) {
         valid = false;
         break;
      }
      if (rig->playback_channels &&
          ((rig->playback_channels != 2 && rig->playback_channels != 4 && rig->playback_channels != 6 && rig->playback_channels != 8) ||
           rig->playback_left_channel >= rig->playback_channels || rig->playback_right_channel >= rig->playback_channels)) {
         valid = false;
         break;
      }
      if (rig->frequency_source_rig[0]) {
         if (!document_uuid_valid(rig->frequency_source_rig) || !strcmp(rig->frequency_source_rig, rig->uuid)) {
            valid = false;
            break;
         }
         g_key_file_set_string(kf, group, "frequency_source_rig", rig->frequency_source_rig);
      }
      if (rig->mode_source_rig[0]) {
         if (!document_uuid_valid(rig->mode_source_rig) || !strcmp(rig->mode_source_rig, rig->uuid)) {
            valid = false;
            break;
         }
         g_key_file_set_string(kf, group, "mode_source_rig", rig->mode_source_rig);
      }
      if (!memchr(rig->key_source, 0, sizeof(rig->key_source)) ||
          !rr_audio_route_key_source_valid(doc, rig->key_source)) {
         valid = false;
         break;
      }
      if (rig->key_source[0]) {
         g_key_file_set_string(kf, group, "key_source", rig->key_source);
      }
      if (rig->playback_channels) {
         g_key_file_set_integer(kf, group, "playback_channels", (int)rig->playback_channels);
         g_key_file_set_integer(kf, group, "playback_left_channel", (int)rig->playback_left_channel);
         g_key_file_set_integer(kf, group, "playback_right_channel", (int)rig->playback_right_channel);
      }
      if (rig->capture_channel > 2) {
         valid = false;
         break;
      }
      if (rig->capture_channel) {
         g_key_file_set_integer(kf, group, "capture_channel", (int)rig->capture_channel - 1);
      }
      if (rig->capture_device[0]) {
         g_key_file_set_string(kf, group, "capture_device", rig->capture_device);
      }
      if (rig->source_endpoint[0]) {
         g_key_file_set_string(kf, group, "source_endpoint", rig->source_endpoint);
      }
      if (rig->sink_endpoint[0]) {
         g_key_file_set_string(kf, group, "sink_endpoint", rig->sink_endpoint);
      }
      if (rig->playback_device[0]) {
         g_key_file_set_string(kf, group, "playback_device", rig->playback_device);
      }
      for (unsigned p = 0; p < RR_AUDIO_ROUTE_RIG_BLOCKS; p++) {
         if (!rig->placed[p]) {
            continue;
         }
         if (!isfinite(rig->x[p]) || !isfinite(rig->y[p]) || rig->x[p] < 0. || rig->y[p] < 0. || rig->x[p] > 100000. || rig->y[p] > 100000.) {
            valid = false;
            break;
         }
         char key[24];
         g_snprintf(key, sizeof(key), "x%u", p);
         g_key_file_set_double(kf, group, key, rig->x[p]);
         g_snprintf(key, sizeof(key), "y%u", p);
         g_key_file_set_double(kf, group, key, rig->y[p]);
      }
   }
   if (doc->sdr_count > RR_AUDIO_ROUTE_MAX_SDR_SLICES) {
      valid = false;
   }
   for (unsigned i = 0; i < doc->sdr_count && valid; i++) {
      const rr_audio_route_sdr_t *slice = &doc->sdrs[i];
      if (!document_sdr_name_valid(slice->name)) {
         valid = false;
         break;
      }
      for (unsigned j = 0; j < i; j++) {
         if (!strcmp(slice->name, doc->sdrs[j].name)) {
            valid = false;
            break;
         }
      }
      if (!valid) {
         break;
      }
      char group[32];
      g_snprintf(group, sizeof(group), "sdr.%u", i);
      g_key_file_set_string(kf, group, "name", slice->name);
      if (slice->frequency_source_rig[0]) {
         if (!document_uuid_valid(slice->frequency_source_rig)) {
            valid = false;
            break;
         }
         g_key_file_set_string(kf, group, "frequency_source_rig", slice->frequency_source_rig);
      }
      if (slice->mode_source_rig[0]) {
         if (!document_uuid_valid(slice->mode_source_rig)) {
            valid = false;
            break;
         }
         g_key_file_set_string(kf, group, "mode_source_rig", slice->mode_source_rig);
      }
      for (unsigned edge = 0; edge < 3; edge++) {
         char key[16];
         g_snprintf(key, sizeof(key), "edge%u", edge);
         g_key_file_set_boolean(kf, group, key, slice->edges[edge]);
      }
      for (unsigned node = 0; node < RR_AUDIO_ROUTE_SDR_BLOCKS; node++) {
         if (!slice->placed[node]) {
            continue;
         }
         if (!isfinite(slice->x[node]) || !isfinite(slice->y[node]) || slice->x[node] < 0. || slice->y[node] < 0. || slice->x[node] > 100000. ||
             slice->y[node] > 100000.) {
            valid = false;
            break;
         }
         char key[16];
         g_snprintf(key, sizeof(key), "x%u", node);
         g_key_file_set_double(kf, group, key, slice->x[node]);
         g_snprintf(key, sizeof(key), "y%u", node);
         g_key_file_set_double(kf, group, key, slice->y[node]);
      }
   }
   if (doc->sink_count > RR_AUDIO_ROUTE_MAX_SINKS || doc->sink_edge_count > RR_AUDIO_ROUTE_MAX_SINK_EDGES) {
      valid = false;
   }
   for (unsigned i = 0; i < doc->sink_count && valid; i++) {
      const rr_audio_route_sink_node_t *node = &doc->sinks[i];
      if (!document_sink_node_valid(node)) {
         valid = false;
         break;
      }
      for (unsigned j = 0; j < i; j++) {
         if (!strcmp(node->name, doc->sinks[j].name)) {
            valid = false;
            break;
         }
      }
      if (!valid) {
         break;
      }
      char group[32];
      g_snprintf(group, sizeof(group), "sink.%u", i);
      g_key_file_set_string(kf, group, "name", node->name);
      g_key_file_set_integer(kf, group, "rate", (gint)node->sample_rate_hz);
      g_key_file_set_integer(kf, group, "channels", (gint)node->channels);
      g_key_file_set_double(kf, group, "x", node->x);
      g_key_file_set_double(kf, group, "y", node->y);
   }
   for (unsigned i = 0; i < doc->sink_edge_count && valid; i++) {
      const rr_audio_route_sink_edge_t *edge = &doc->sink_edges[i];
      if (!document_sink_edge_valid(doc, edge)) {
         valid = false;
         break;
      }
      for (unsigned j = 0; j < i; j++) {
         const rr_audio_route_sink_edge_t *prior = &doc->sink_edges[j];
         if (!strcmp(prior->rig_uuid, edge->rig_uuid) && prior->source_channel == edge->source_channel && prior->sink_index == edge->sink_index &&
             prior->sink_channel == edge->sink_channel) {
            valid = false;
            break;
         }
      }
      if (!valid) {
         break;
      }
      char group[32];
      g_snprintf(group, sizeof(group), "sink-edge.%u", i);
      g_key_file_set_string(kf, group, "rig_uuid", edge->rig_uuid);
      g_key_file_set_integer(kf, group, "source_channel", (gint)edge->source_channel);
      g_key_file_set_integer(kf, group, "sink_index", (gint)edge->sink_index);
      g_key_file_set_integer(kf, group, "sink_channel", (gint)edge->sink_channel);
      g_key_file_set_integer(kf, group, "gain_percent", (gint)edge->gain_percent);
   }
   if (doc->capture_count > RR_AUDIO_ROUTE_MAX_CAPTURES || doc->capture_edge_count > RR_AUDIO_ROUTE_MAX_CAPTURE_EDGES) {
      valid = false;
   }
   for (unsigned i = 0; i < doc->capture_count && valid; i++) {
      const rr_audio_route_capture_node_t *node = &doc->captures[i];
      if (!document_capture_node_valid(doc, node)) {
         valid = false;
         break;
      }
      for (unsigned j = 0; j < i; j++) {
         if ((node->name[0] && !strcmp(node->name, doc->captures[j].name)) || (node->sink_ref && node->sink_ref == doc->captures[j].sink_ref) ||
             (node->virtual_slot && node->virtual_slot == doc->captures[j].virtual_slot)) {
            valid = false;
         }
      }
      if (!valid) {
         break;
      }
      char group[32];
      g_snprintf(group, sizeof(group), "capture.%u", i);
      g_key_file_set_string(kf, group, "name", node->name);
      g_key_file_set_integer(kf, group, "rate", (int)node->sample_rate_hz);
      g_key_file_set_integer(kf, group, "channels", (int)node->channels);
      g_key_file_set_double(kf, group, "x", node->x);
      g_key_file_set_double(kf, group, "y", node->y);
      if (node->sink_ref) {
         g_key_file_set_integer(kf, group, "sink_ref", (int)node->sink_ref);
      }
      if (node->virtual_slot)
         g_key_file_set_integer(kf, group, "virtual_slot", (int)node->virtual_slot);
      if (node->generator_configured) {
         double params[5];
         memcpy(params, node->generator_params, sizeof(params));
         g_key_file_set_double_list(kf, group, "generator", params, G_N_ELEMENTS(params));
      }
   }
   for (unsigned i = 0; i < doc->capture_edge_count && valid; i++) {
      const rr_audio_route_capture_edge_t *edge = &doc->capture_edges[i];
      if (!document_capture_edge_valid(doc, edge)) {
         valid = false;
         break;
      }
      for (unsigned j = 0; j < i; j++) {
         const rr_audio_route_capture_edge_t *old = &doc->capture_edges[j];
         if (old->capture_index == edge->capture_index && old->source_channel == edge->source_channel && !g_ascii_strcasecmp(old->rig_uuid, edge->rig_uuid) &&
             old->target_channel == edge->target_channel) {
            valid = false;
         }
      }
      if (!valid) {
         break;
      }
      char group[32];
      g_snprintf(group, sizeof(group), "capture-edge.%u", i);
      g_key_file_set_integer(kf, group, "capture_index", (int)edge->capture_index);
      g_key_file_set_integer(kf, group, "source_channel", (int)edge->source_channel);
      g_key_file_set_string(kf, group, "rig_uuid", edge->rig_uuid);
      g_key_file_set_integer(kf, group, "target_channel", (int)edge->target_channel);
      g_key_file_set_integer(kf, group, "gain_percent", (int)edge->gain_percent);
   }
   if (doc->modem_count > RR_AUDIO_ROUTE_MAX_MODEMS) {
      valid = false;
   }
   for (unsigned i = 0; i < doc->modem_count && valid; i++) {
      const rr_audio_route_modem_t *modem = &doc->modems[i];
      if (!document_uuid_valid(modem->rig_uuid) || !document_modem_name_valid(modem->name)) {
         valid = false;
         break;
      }
      for (unsigned j = 0; j < i; j++) {
         if (!g_ascii_strcasecmp(doc->modems[j].rig_uuid, modem->rig_uuid) && !strcmp(doc->modems[j].name, modem->name)) {
            valid = false;
            break;
         }
      }
      if (!valid) {
         break;
      }
      char group[32];
      g_snprintf(group, sizeof(group), "modem.%u", i);
      g_key_file_set_string(kf, group, "rig_uuid", modem->rig_uuid);
      g_key_file_set_string(kf, group, "name", modem->name);
      g_key_file_set_boolean(kf, group, "network", modem->network);
      g_key_file_set_boolean(kf, group, "playback", modem->playback);
      if (!modem->hq_input) {
         g_key_file_set_boolean(kf, group, "hq_input", FALSE);
      }
      if (modem->inherit_routing) {
         g_key_file_set_boolean(kf, group, "inherit_routing", TRUE);
      }
      if (modem->placed) {
         if (!isfinite(modem->x) || !isfinite(modem->y) || modem->x < 0. || modem->y < 0. || modem->x > 100000. || modem->y > 100000.) {
            valid = false;
            break;
         }
         g_key_file_set_double(kf, group, "x", modem->x);
         g_key_file_set_double(kf, group, "y", modem->y);
      }
   }
   if (doc->tone_count > RR_AUDIO_ROUTE_MAX_TONES) {
      valid = false;
   }
   for (unsigned i = 0; valid && i < doc->tone_count; i++) {
      const rr_audio_route_tone_t *tone = &doc->tones[i];
      valid = rr_audio_route_tone_valid(tone);
      for (unsigned j = 0; valid && j < i; j++) {
         if (!strcmp(tone->id, doc->tones[j].id)) {
            valid = false;
         }
      }
      if (!valid) {
         break;
      }
      char group[80];
      g_snprintf(group, sizeof(group), "tone.%s", tone->id);
      g_key_file_set_string(kf, group, "source_rig", tone->source_rig);
      g_key_file_set_double(kf, group, "frequency_hz", tone->frequency_hz);
      g_key_file_set_double(kf, group, "threshold_dbfs", tone->threshold_dbfs);
      g_key_file_set_double(kf, group, "tolerance_hz", tone->tolerance_hz);
      g_key_file_set_double(kf, group, "purity", tone->purity);
      g_key_file_set_string(kf, group, "source_bus", rr_audio_tone_bus_name(tone->source_bus));
      g_key_file_set_double(kf, group, "x", tone->x);
      g_key_file_set_double(kf, group, "y", tone->y);
   }
   if(doc->addon_count > RR_AUDIO_ROUTE_MAX_ADDONS) valid=false;
   for(unsigned i=0;valid && i<doc->addon_count;i++) {
      const rr_audio_route_addon_t *node=&doc->addons[i];
      valid=document_addon_valid(node);
      for(unsigned j=0;valid && j<i;j++)
         if(!strcmp(node->id,doc->addons[j].id)) valid=false;
      if(!valid) break;
      char group[112];
      g_snprintf(group,sizeof(group),"addon.%s",node->id);
      g_key_file_set_string(kf,group,"plugin_id",node->plugin_id);
      g_key_file_set_string(kf,group,"state",node->state);
      g_key_file_set_string(kf,group,"label",node->label);
      g_key_file_set_double(kf,group,"x",node->x);
      g_key_file_set_double(kf,group,"y",node->y);
   }
   if(doc->ic_link_count>RR_AUDIO_ROUTE_MAX_IC_LINKS) valid=false;
   for(unsigned i=0;valid && i<doc->ic_link_count;i++) {
      const rr_audio_route_ic_link_t *link=&doc->ic_links[i];
      if(!ic_link_identifier_valid(link->source,sizeof(link->source),false) ||
         !ic_link_identifier_valid(link->source_pin,sizeof(link->source_pin),true) ||
         !ic_link_identifier_valid(link->target,sizeof(link->target),false) ||
         !ic_link_identifier_valid(link->target_pin,sizeof(link->target_pin),true)) {
         valid=false;break;
      }
      char group[40];
      g_snprintf(group,sizeof(group),"ic-link.%u",i);
      g_key_file_set_string(kf,group,"source",link->source);
      g_key_file_set_string(kf,group,"output",link->source_pin);
      g_key_file_set_string(kf,group,"target",link->target);
      g_key_file_set_string(kf,group,"input",link->target_pin);
   }
   /* Preserve hierarchy as one revisioned catalog, not a separate client
    * preference or a base64 layout. Invalid drafts cannot be serialized. */
   if (valid && doc->compound_catalog[0]) {
      size_t length=strnlen(doc->compound_catalog,sizeof(doc->compound_catalog));
      if (length==sizeof(doc->compound_catalog)) valid=false;
      else {
         rr_compound_catalog_t *catalog=rr_compound_catalog_parse(doc->compound_catalog,NULL,0);
         if (!catalog) valid=false;
         else {
            for(unsigned i=0;i<doc->addon_count;i++) {
               const rr_audio_route_addon_t *node=&doc->addons[i];
               if(strcmp(node->plugin_id,RR_AUDIO_ROUTE_IC_PLUGIN)) continue;
               const char *id=rr_audio_route_compound_instance_definition(node);
               if(!id || !rr_compound_catalog_graph(catalog,id)) {
                  valid=false;
                  break;
               }
            }
            for(unsigned i=0;valid && i<doc->ic_link_count;i++)
               valid=ic_link_validate(doc,catalog,&doc->ic_links[i],NULL,0);
            if(valid) g_key_file_set_string(kf,"audio-routing",
                "compound-catalog",doc->compound_catalog);
            rr_compound_catalog_free(catalog);
         }
      }
   }
   /* Every native switch cable remains type/rate validated without an
    * external IC catalog. Unknown add-ons cannot gain PCM execution. */
   if(!doc->compound_catalog[0])
      for(unsigned i=0;valid && i<doc->ic_link_count;i++)
         valid=ic_link_validate(doc,NULL,&doc->ic_links[i],NULL,0);
   if(!doc->compound_catalog[0])
      for(unsigned i=0;i<doc->addon_count;i++)
         if(!strcmp(doc->addons[i].plugin_id,RR_AUDIO_ROUTE_IC_PLUGIN))
            valid=false;
   gchar *out = valid ? g_key_file_to_data(kf, NULL, NULL) : NULL;
   g_key_file_unref(kf);
   return out;
}
/* One-way upgrade of saved 14-slot beta layouts to the 12-node graph.
 * The old rig-owned microphone (slot 1) and speaker (slot 13) are
 * discarded; all remaining coordinates retain their actual block identity.
 * Once saved again the document is version 7 with no phantom slots. */
static bool document_upgrade_v6_rig_layout(GKeyFile *kf) {
   static const unsigned old_index[RR_AUDIO_ROUTE_RIG_BLOCKS] =
      {0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
   gsize count = 0;
   gchar **groups = g_key_file_get_groups(kf, &count);
   bool ok = true;
   for (gsize i = 0; ok && i < count; i++) {
      const char *group = groups[i];
      if (!g_str_has_prefix(group, "rig.")) continue;
      /* Beta graphs written after the slot removal already have 12 slots. */
      if (!g_key_file_has_key(kf, group, "x12", NULL) &&
          !g_key_file_has_key(kf, group, "x13", NULL) &&
          !g_key_file_has_key(kf, group, "y12", NULL) &&
          !g_key_file_has_key(kf, group, "y13", NULL))
         continue;
      bool present[RR_AUDIO_ROUTE_RIG_BLOCKS] = {false};
      double x[RR_AUDIO_ROUTE_RIG_BLOCKS] = {0}, y[RR_AUDIO_ROUTE_RIG_BLOCKS] = {0};
      for (unsigned n = 0; n < RR_AUDIO_ROUTE_RIG_BLOCKS; n++) {
         char xkey[24], ykey[24];
         g_snprintf(xkey, sizeof(xkey), "x%u", old_index[n]);
         g_snprintf(ykey, sizeof(ykey), "y%u", old_index[n]);
         bool has_x = g_key_file_has_key(kf, group, xkey, NULL);
         bool has_y = g_key_file_has_key(kf, group, ykey, NULL);
         if (has_x != has_y) { ok = false; break; }
         if (!has_x) continue;
         GError *err = NULL;
         x[n] = g_key_file_get_double(kf, group, xkey, &err);
         if (!err) y[n] = g_key_file_get_double(kf, group, ykey, &err);
         if (err) { g_clear_error(&err); ok = false; break; }
         present[n] = true;
      }
      if (!ok) break;
      for (unsigned n = 0; n < 14u; n++) {
         char xkey[24], ykey[24];
         g_snprintf(xkey, sizeof(xkey), "x%u", n);
         g_snprintf(ykey, sizeof(ykey), "y%u", n);
         g_key_file_remove_key(kf, group, xkey, NULL);
         g_key_file_remove_key(kf, group, ykey, NULL);
      }
      for (unsigned n = 0; n < RR_AUDIO_ROUTE_RIG_BLOCKS; n++) {
         if (!present[n]) continue;
         char xkey[24], ykey[24];
         g_snprintf(xkey, sizeof(xkey), "x%u", n);
         g_snprintf(ykey, sizeof(ykey), "y%u", n);
         g_key_file_set_double(kf, group, xkey, x[n]);
         g_key_file_set_double(kf, group, ykey, y[n]);
      }
   }
   g_strfreev(groups);
   return ok;
}
bool rr_audio_route_document_parse(const char *text, rr_audio_route_document_t *out, char *error, size_t error_size) {
   if (error && error_size) {
      error[0] = 0;
   }
   if (!out || !text || !*text || strlen(text) > 524288) {
      if (error && error_size)
         g_snprintf(error,error_size,"Invalid PCM graph (%s)",
            !out ? "missing parse destination" :
            !text || !*text ? "empty routing payload" :
            "routing payload exceeds 524288 bytes");
      return false;
   }
   GKeyFile *kf = g_key_file_new();
   GError *e = NULL;
   bool ok = false;
   char failed_group[96] = "";
   const char *failure_phase = "header or syntax";
   if (!g_key_file_load_from_data(kf, text, -1, G_KEY_FILE_NONE, &e)) {
      if (error && error_size)
         g_snprintf(error, error_size, "Invalid PCM graph (keyfile syntax: %.170s)",
                    e ? e->message : "malformed data");
      g_clear_error(&e);
      goto done;
   }
   gint version = g_key_file_get_integer(kf, "audio-routing", "version", &e);
   if (e) {
      if (error && error_size)
         g_snprintf(error, error_size, "Invalid PCM graph (missing/invalid [audio-routing] version: %.150s)", e->message);
      g_clear_error(&e);
      goto done;
   }
   if (version != 6 && version != 7) {
      if (error && error_size)
         g_snprintf(error, error_size,
                    "Unsupported PCM graph version %d (this build accepts versions 6 and 7)", version);
      goto done;
   }
   /* Upgrade saved v6 layout in memory only. All current structural and
    * executable graph checks still apply; no implicit audio routes. */
   if (version == 6 && !document_upgrade_v6_rig_layout(kf)) {
      if (error && error_size) {
         g_snprintf(error, error_size, "Invalid v6 PCM graph: incomplete or malformed legacy rig coordinates");
      }
      goto done;
   }
   rr_audio_route_document_t *staged = g_new0(rr_audio_route_document_t, 1);
   rr_audio_route_document_init(staged);
   if (version == 6 || version == 7) {
      if (!document_keys_valid(kf, "audio-routing", true)) {
         ok = false;
         failure_phase = "unsupported [audio-routing] header keys (client/server model mismatch)";
      } else if (!document_read_state(kf, "audio-routing", &staged->defaults)) {
         ok = false;
         failure_phase = "invalid or missing [audio-routing] PCM state fields";
      } else
         ok = true;
      if (ok && g_key_file_has_key(kf,"audio-routing","compound-catalog",NULL)) {
         gchar *serialized=g_key_file_get_string(kf,"audio-routing","compound-catalog",&e);
         ok=!e && serialized && rr_audio_route_document_compounds_put(
            staged,serialized,error,error_size);
         g_clear_error(&e);
         g_free(serialized);
         if (!ok) failure_phase="compound-catalog";
      }
      gsize count = 0;
      gchar **groups = g_key_file_get_groups(kf, &count);
      const gsize group_limit = RR_AUDIO_ROUTE_MAX_RIGS + RR_AUDIO_ROUTE_MAX_MODEMS +
         RR_AUDIO_ROUTE_MAX_SINKS + RR_AUDIO_ROUTE_MAX_SINK_EDGES +
         RR_AUDIO_ROUTE_MAX_CAPTURES + RR_AUDIO_ROUTE_MAX_CAPTURE_EDGES +
         RR_AUDIO_ROUTE_MAX_SDR_SLICES + RR_AUDIO_ROUTE_MAX_PAGES +
         RR_AUDIO_ROUTE_MAX_PAGE_BLOCKS +
         RR_AUDIO_ROUTE_MAX_TRUNKS * (RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS + 1u +
                                      RR_AUDIO_ROUTE_COMPOUND_MAX_CONTROLS) +
         RR_AUDIO_ROUTE_MAX_TONES + RR_AUDIO_ROUTE_MAX_ADDONS +
         RR_AUDIO_ROUTE_MAX_IC_LINKS + 1u;
      if (count > group_limit) {
         ok = false;
         failure_phase = "too many graph sections";
         if (error && error_size)
            g_snprintf(error, error_size,
               "Invalid PCM graph (section capacity: %" G_GSIZE_FORMAT
               " groups exceeds %" G_GSIZE_FORMAT ")", count, group_limit);
      }
      for (gsize i = 0; ok && i < count; i++) {
         const char *group = groups[i];
         g_strlcpy(failed_group, group, sizeof(failed_group));
         failure_phase = "section";
         if (!strcmp(group, "audio-routing")) {
            continue;
         }
         if (g_str_has_prefix(group,"ic-link.")) {
            static const char *const keys[]={"source","output","target","input"};
            if(staged->ic_link_count>=RR_AUDIO_ROUTE_MAX_IC_LINKS ||
               !document_group_keys(kf,group,keys,G_N_ELEMENTS(keys))) {
               ok=false;break;
            }
            rr_audio_route_ic_link_t link={0};
            gchar *source=g_key_file_get_string(kf,group,"source",&e);
            gchar *output=e?NULL:g_key_file_get_string(kf,group,"output",&e);
            gchar *target=e?NULL:g_key_file_get_string(kf,group,"target",&e);
            gchar *input=e?NULL:g_key_file_get_string(kf,group,"input",&e);
            if(e || !source || !output || !target || !input ||
               strlen(source)>=sizeof(link.source) ||
               strlen(output)>=sizeof(link.source_pin) ||
               strlen(target)>=sizeof(link.target) ||
               strlen(input)>=sizeof(link.target_pin)) ok=false;
            else {
               g_strlcpy(link.source,source,sizeof(link.source));
               g_strlcpy(link.source_pin,output,sizeof(link.source_pin));
               g_strlcpy(link.target,target,sizeof(link.target));
               g_strlcpy(link.target_pin,input,sizeof(link.target_pin));
               /* The catalog and add-on nodes may occur later in the
                * snapshot; validate the complete set after parsing. */
               staged->ic_links[staged->ic_link_count++]=link;
            }
            g_free(source);g_free(output);g_free(target);g_free(input);
            g_clear_error(&e);
            if(!ok) break;
            continue;
         }
         if (g_str_has_prefix(group,"addon.")) {
            static const char *const keys[]={"plugin_id","state","x","y","label"};
            const gboolean has_label=g_key_file_has_key(kf,group,"label",NULL);
            if(staged->addon_count >= RR_AUDIO_ROUTE_MAX_ADDONS ||
               !document_group_keys(kf,group,keys,has_label?5u:4u)) {
               ok=false;break;
            }
            rr_audio_route_addon_t node={0};
            gchar *plugin=g_key_file_get_string(kf,group,"plugin_id",&e);
            gchar *state=e?NULL:g_key_file_get_string(kf,group,"state",&e);
            gchar *label=e?NULL:(has_label?
               g_key_file_get_string(kf,group,"label",&e):g_strdup(""));
            double x=e?0:g_key_file_get_double(kf,group,"x",&e);
            double y=e?0:g_key_file_get_double(kf,group,"y",&e);
            if(!e && strlen(group+6)<sizeof(node.id) &&
               plugin && strlen(plugin)<sizeof(node.plugin_id) &&
               state && strlen(state)<sizeof(node.state) &&
               label && strlen(label)<sizeof(node.label)) {
               g_strlcpy(node.id,group+6,sizeof(node.id));
               g_strlcpy(node.plugin_id,plugin,sizeof(node.plugin_id));
               g_strlcpy(node.state,state,sizeof(node.state));
               g_strlcpy(node.label,label,sizeof(node.label));
               node.x=x;node.y=y;
               for(unsigned j=0;j<staged->addon_count;j++)
                  if(!strcmp(node.id,staged->addons[j].id)) ok=false;
               if(ok) ok=rr_audio_route_document_addon_put(staged,&node);
            } else ok=false;
            g_free(plugin);g_free(state);g_free(label);
            g_clear_error(&e);
            if(!ok) break;
            continue;
         }
         if (g_str_has_prefix(group, "tone.")) {
            static const char *const keys[] = {"source_rig", "frequency_hz", "threshold_dbfs", "tolerance_hz", "purity", "source_bus", "x", "y"};
            const bool extended = g_key_file_has_key(kf, group, "source_bus", NULL);
            if (staged->tone_count >= RR_AUDIO_ROUTE_MAX_TONES || strlen(group + 5) >= 64 ||
                !document_group_keys(kf, group, keys, extended ? G_N_ELEMENTS(keys) : 5u)) {
               ok = false;
               break;
            }
            rr_audio_route_tone_t *tone = &staged->tones[staged->tone_count];
            gchar *source = g_key_file_get_string(kf, group, "source_rig", &e);
            double frequency = e ? 0. : g_key_file_get_double(kf, group, "frequency_hz", &e);
            double threshold = e ? 0. : g_key_file_get_double(kf, group, "threshold_dbfs", &e);
            double tolerance = e ? 0. : g_key_file_get_double(kf, group, "tolerance_hz", &e);
            double purity = e ? 0. : g_key_file_get_double(kf, group, "purity", &e);
            gchar *bus = extended && !e ? g_key_file_get_string(kf, group, "source_bus", &e) : NULL;
            double x = extended && !e ? g_key_file_get_double(kf, group, "x", &e) : 0.;
            double y = extended && !e ? g_key_file_get_double(kf, group, "y", &e) : 0.;
            if (e || (extended && !rr_audio_tone_bus_parse(bus, &tone->source_bus)) || !source || strlen(source) >= sizeof(tone->source_rig) ||
                !isfinite(frequency) || frequency < 100. || frequency > 7000. ||
                !isfinite(threshold) || threshold < -100. || threshold > 0. ||
                !isfinite(tolerance) || tolerance < 5. || tolerance > 500. ||
                !isfinite(purity) || purity < 0. || purity > 1.) {
               ok = false;
            } else {
               g_strlcpy(tone->id, group + 5, sizeof(tone->id));
               g_strlcpy(tone->source_rig, source, sizeof(tone->source_rig));
               tone->frequency_hz = (float)frequency;
               tone->threshold_dbfs = (float)threshold;
               tone->tolerance_hz = (float)tolerance;
               tone->purity = (float)purity;
               tone->x = x;
               tone->y = y;
               ok = rr_audio_route_tone_valid(tone);
               if (ok) {
                  staged->tone_count++;
               }
            }
            g_free(bus);
            g_free(source);
            g_clear_error(&e);
            continue;
         }
         if (g_str_has_prefix(group,"trunk-face.")) {
            gchar **parts=g_strsplit(group+11,".",3);
            char *e0=NULL,*e1=NULL;
            guint64 ti=parts[0]&&*parts[0]?g_ascii_strtoull(parts[0],&e0,10):G_MAXUINT64;
            guint64 ci=parts[1]&&*parts[1]?g_ascii_strtoull(parts[1],&e1,10):G_MAXUINT64;
            static const char *const keys[]={"id","label","kind","x","y"};
            if (!parts[0] || !parts[1] || parts[2] || !e0 || *e0 ||
                !e1 || *e1 || ti>=RR_AUDIO_ROUTE_MAX_TRUNKS ||
                ci>=RR_AUDIO_ROUTE_COMPOUND_MAX_CONTROLS ||
                !document_group_keys(kf,group,keys,G_N_ELEMENTS(keys))) {
               g_strfreev(parts);ok=false;break;
            }
            gchar *id=g_key_file_get_string(kf,group,"id",&e);
            gchar *label=e?NULL:g_key_file_get_string(kf,group,"label",&e);
            gint kind=e?-1:g_key_file_get_integer(kf,group,"kind",&e);
            double x=e?0.:g_key_file_get_double(kf,group,"x",&e);
            double y=e?0.:g_key_file_get_double(kf,group,"y",&e);
            rr_audio_route_face_control_t *ctl=
               &staged->trunks[(unsigned)ti].face_controls[(unsigned)ci];
            if (e || !id || !label || kind<0 ||
                strlen(id)>=sizeof(ctl->id) ||
                strlen(label)>=sizeof(ctl->label)) ok=false;
            else {
               g_strlcpy(ctl->id,id,sizeof(ctl->id));
               g_strlcpy(ctl->label,label,sizeof(ctl->label));
               ctl->kind=(unsigned)kind;ctl->x=x;ctl->y=y;
               ok=audio_compound_face_valid(ctl);
               if (ok) {
                  staged->trunks[(unsigned)ti].face_control_count=
                     MAX(staged->trunks[(unsigned)ti].face_control_count,(unsigned)ci+1u);
                  staged->trunk_count=MAX(staged->trunk_count,(unsigned)ti+1u);
               }
            }
            g_free(id);g_free(label);g_clear_error(&e);g_strfreev(parts);
            if (!ok) break;
            continue;
         }
         if (g_str_has_prefix(group, "trunk-wire.")) {
            gchar **parts = g_strsplit(group + 11, ".", 3);
            char *end0 = NULL, *end1 = NULL;
            guint64 ti = parts[0] && *parts[0] ? g_ascii_strtoull(parts[0], &end0, 10) : G_MAXUINT64;
            guint64 ci = parts[1] && *parts[1] ? g_ascii_strtoull(parts[1], &end1, 10) : G_MAXUINT64;
            if (!parts[0] || !parts[1] || parts[2] || !end0 || *end0 || !end1 || *end1 || ti >= RR_AUDIO_ROUTE_MAX_TRUNKS ||
                ci >= RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS) {
               g_strfreev(parts);
               ok = false;
               break;
            }
            static const char *const keys[] = {"type", "role", "direction", "source", "destination", "source_pin", "destination_pin"};
            if (!document_group_keys(kf, group, keys, 7)) {
               g_strfreev(parts);
               ok = false;
               break;
            }
            gint type = g_key_file_get_integer(kf, group, "type", &e);
            gint role = e ? 0 : g_key_file_get_integer(kf, group, "role", &e);
            gint direction = e ? 0 : g_key_file_get_integer(kf, group, "direction", &e);
            gchar *source = e ? NULL : g_key_file_get_string(kf, group, "source", &e);
            gchar *destination = e ? NULL : g_key_file_get_string(kf, group, "destination", &e);
            gint source_pin = e ? 0 : g_key_file_get_integer(kf, group, "source_pin", &e);
            gint destination_pin = e ? 0 : g_key_file_get_integer(kf, group, "destination_pin", &e);
            if (e || type < 1 || type > 7 || role < 0 || role > 2 || direction < 1 || direction > 2 || !source || !destination || strlen(source) >= 128 ||
                strlen(destination) >= 128 || source_pin < 0 || destination_pin < 0 || source_pin > 63 || destination_pin > 63) {
               ok = false;
            } else {
               rr_audio_route_trunk_t *t = &staged->trunks[(unsigned)ti];
               rr_audio_route_trunk_circuit_t *ch = &t->channel[(unsigned)ci];
               *ch = (rr_audio_route_trunk_circuit_t){.type = (unsigned)type,
                                                      .role = (unsigned)role,
                                                      .direction = (unsigned)direction,
                                                      .source_pin = (unsigned)source_pin,
                                                      .destination_pin = (unsigned)destination_pin};
               g_strlcpy(ch->source, source, sizeof(ch->source));
               g_strlcpy(ch->destination, destination, sizeof(ch->destination));
               t->circuits = MAX(t->circuits, (unsigned)ci + 1);
            }
            g_free(source);
            g_free(destination);
            g_clear_error(&e);
            g_strfreev(parts);
            continue;
         }
         if (g_str_has_prefix(group, "trunk.")) {
            unsigned index = 0;
            if (!document_group_index(group, "trunk.", RR_AUDIO_ROUTE_MAX_TRUNKS, &index)) {
               ok = false;
               break;
            }
            const gboolean has_label=g_key_file_has_key(kf,group,"label",NULL);
            const gboolean has_compound=g_key_file_has_key(kf,group,"compound_page",NULL);
            const gboolean has_shape=g_key_file_has_key(kf,group,"compound_shape",NULL);
            const char *keys[19]={"id","page0","page1","x0","y0","x1","y1"};
            size_t key_count=7;
            if (has_label) keys[key_count++]="label";
            if (has_compound) {
               keys[key_count++]="compound_page";
               keys[key_count++]="compound_shape";
            }
            const gboolean has_switch=g_key_file_has_key(kf,group,"switch_mode",NULL);
            const gboolean has_selection=g_key_file_has_key(kf,group,"switch_selected",NULL);
            if (has_switch) {
               keys[key_count++]="switch_mode";
               keys[key_count++]="switch_selected";
            }
            const gboolean has_cv=g_key_file_has_key(kf,group,"switch_cv_source",NULL);
            const gboolean has_cv_pin=g_key_file_has_key(kf,group,"switch_cv_pin",NULL);
            const gboolean has_cv_face=g_key_file_has_key(kf,group,"switch_cv_face",NULL);
            const gboolean has_rate=g_key_file_has_key(kf,group,"switch_rate_hz",NULL);
            if(has_cv) {
               keys[key_count++]="switch_cv_source";
               keys[key_count++]="switch_cv_pin";
               keys[key_count++]="switch_cv_face";
            }
            if(has_rate) keys[key_count++]="switch_rate_hz";
            const gboolean has_common_face=
               g_key_file_has_key(kf,group,"switch_common_face",NULL);
            const gboolean has_common=
               g_key_file_has_key(kf,group,"switch_common_node",NULL);
            const gboolean has_common_pin=
               g_key_file_has_key(kf,group,"switch_common_pin",NULL);
            if(has_common_face) keys[key_count++]="switch_common_face";
            if(has_common) {
               keys[key_count++]="switch_common_node";
               keys[key_count++]="switch_common_pin";
            }
            if(has_common!=has_common_pin ||
                (has_common && !has_switch) ||
                (has_common_face && !has_switch) ||
                has_cv!=has_cv_pin || has_cv!=has_cv_face ||
                (has_cv && !has_switch) ||
                has_compound!=has_shape || has_switch!=has_selection ||
                !document_group_keys(kf,group,keys,key_count)) {
               ok = false;
               break;
            }
            gchar *id = g_key_file_get_string(kf, group, "id", &e);
            gchar *label = g_key_file_has_key(kf, group, "label", NULL)
                               ? g_key_file_get_string(kf, group, "label", &e) : NULL;
            gint page0 = e ? 0 : g_key_file_get_integer(kf, group, "page0", &e);
            gint page1 = e ? 0 : g_key_file_get_integer(kf, group, "page1", &e);
            double x0 = e ? 0 : g_key_file_get_double(kf, group, "x0", &e);
            double y0 = e ? 0 : g_key_file_get_double(kf, group, "y0", &e);
            double x1 = e ? 0 : g_key_file_get_double(kf, group, "x1", &e);
            double y1 = e ? 0 : g_key_file_get_double(kf, group, "y1", &e);
            gint switch_mode=has_switch && !e ?
               g_key_file_get_integer(kf,group,"switch_mode",&e) : 0;
            gint switch_selected=has_selection && !e ?
               g_key_file_get_integer(kf,group,"switch_selected",&e) : 0;
            gchar *cv_source=has_cv && !e ?
               g_key_file_get_string(kf,group,"switch_cv_source",&e):NULL;
            gint cv_pin=has_cv && !e ?
               g_key_file_get_integer(kf,group,"switch_cv_pin",&e):0;
            gint cv_face=has_cv && !e ?
               g_key_file_get_integer(kf,group,"switch_cv_face",&e):0;
            gint switch_rate=has_rate && !e ?
               g_key_file_get_integer(kf,group,"switch_rate_hz",&e):0;
            gchar *common_node=has_common && !e?
               g_key_file_get_string(kf,group,"switch_common_node",&e):NULL;
            gint common_pin=has_common && !e?
               g_key_file_get_integer(kf,group,"switch_common_pin",&e):0;
            gint common_face=has_common_face && !e?
               g_key_file_get_integer(kf,group,"switch_common_face",&e):
               (switch_mode==1?1:0);
            gint compound_page=has_compound && !e ?
               g_key_file_get_integer(kf,group,"compound_page",&e) : 0;
            gint compound_shape=has_compound && !e ?
               g_key_file_get_integer(kf,group,"compound_shape",&e) : 0;
            const char *reason = NULL;
            if (e)
               reason = e->message;
            else if (!id || !*id || strlen(id) >= 64)
               reason = "missing, empty or oversized trunk id";
            else if (label && !audio_trunk_label_valid(label))
               reason = "invalid trunk label (UTF-8, length or control characters)";
            else if (page0 < 1 || page1 < 1)
               reason = "invalid trunk page0/page1";
            else if (switch_mode<0 || switch_mode>2 ||
                     switch_selected<0 ||
                     switch_selected>(gint)RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS ||
                     (switch_mode && has_compound) ||
                     (has_cv && (!cv_source || !*cv_source ||
                          strlen(cv_source)>=128 || cv_pin<0 ||
                          cv_face<0 || cv_face>1)) ||
                     (switch_rate!=0 && switch_rate!=16000 &&
                          switch_rate!=44100 && switch_rate!=48000) ||
                     (has_common && (!common_node || !*common_node ||
                         strlen(common_node)>=128 || common_pin<0)) ||
                     common_face<0 || common_face>1)
               reason = "invalid trunk switch configuration";
            else if (has_compound && (compound_page!=page1 ||
                      page0==page1 || compound_shape<0 || compound_shape>11))
               reason = "invalid compound inside page or shape";
            else if (!isfinite(x0) || !isfinite(y0) || !isfinite(x1) || !isfinite(y1) ||
                     x0 < 0 || y0 < 0 || x1 < 0 || y1 < 0 ||
                     x0 > 100000 || y0 > 100000 || x1 > 100000 || y1 > 100000)
               reason = "invalid trunk x0/y0/x1/y1 coordinates";
            if (reason) {
               if (error && error_size)
                  g_snprintf(error, error_size, "Invalid PCM graph (section: %s: %s)", group, reason);
               ok = false;
            } else {
               rr_audio_route_trunk_t *t = &staged->trunks[index];
               g_strlcpy(t->id, id, sizeof(t->id));
               if (label) g_strlcpy(t->label, label, sizeof(t->label));
               t->page[0] = (unsigned)page0;
               t->page[1] = (unsigned)page1;
               t->switch_mode=(unsigned)switch_mode;
               t->switch_selected=(unsigned)switch_selected;
               if(cv_source) g_strlcpy(t->switch_cv_source,cv_source,
                                      sizeof(t->switch_cv_source));
               t->switch_cv_pin=(unsigned)cv_pin;
               t->switch_cv_face=(unsigned)cv_face;
               t->switch_rate_hz=(unsigned)switch_rate;
               if(common_node) g_strlcpy(t->switch_common_node,common_node,
                                         sizeof(t->switch_common_node));
               t->switch_common_pin=(unsigned)common_pin;
               t->switch_common_face=(unsigned)common_face;
               t->compound_page=(unsigned)compound_page;
               t->compound_shape=(unsigned)compound_shape;
               t->x[0] = x0;
               t->y[0] = y0;
               t->x[1] = x1;
               t->y[1] = y1;
               staged->trunk_count = MAX(staged->trunk_count, index + 1);
            }
            g_free(label);
            g_free(cv_source);
            g_free(common_node);
            g_free(id);
            g_clear_error(&e);
            continue;
         }
         if (g_str_has_prefix(group, "page.")) {
            unsigned id = 0;
            if (!document_group_index(group, "page.", UINT_MAX, &id) || !id || (id != 1 && staged->page_count >= RR_AUDIO_ROUTE_MAX_PAGES)) {
               ok = false;
               break;
            }
            const bool typed = g_key_file_has_key(kf, group, "type", NULL);
            static const char *const legacy_keys[] = {"title", "description"};
            static const char *const typed_keys[] = {"title", "description", "type"};
            if (!document_group_keys(kf, group, typed ? typed_keys : legacy_keys, typed ? 3 : 2)) {
               ok = false;
               break;
            }
            gchar *title = g_key_file_get_string(kf, group, "title", &e);
            gchar *description = e ? NULL : g_key_file_get_string(kf, group, "description", &e);
            gint type = typed && !e ? g_key_file_get_integer(kf, group, "type", &e) : 0;
            if (e || type < 0 || type > RR_AUDIO_PAGE_LV2 ||
                (id == 1 && type != RR_AUDIO_PAGE_ROUTING) ||
                !document_page_text_valid(title, 80) || !document_page_text_valid(description, 256)) {
               ok = false;
            } else {
               unsigned index = id == 1 ? 0 : staged->page_count++;
               rr_audio_route_page_t *page = &staged->pages[index];
               *page = (rr_audio_route_page_t){.id = id, .type = (rr_audio_page_type_t)type};
               g_strlcpy(page->title, title, sizeof(page->title));
               g_strlcpy(page->description, description, sizeof(page->description));
            }
            g_free(title);
            g_free(description);
            g_clear_error(&e);
            continue;
         }
         if (g_str_has_prefix(group, "placement.")) {
            unsigned index = 0;
            if (!document_group_index(group, "placement.", RR_AUDIO_ROUTE_MAX_PAGE_BLOCKS, &index)) {
               ok = false;
               break;
            }
            static const char *const keys[] = {"block", "page"};
            if (!document_group_keys(kf, group, keys, 2)) {
               ok = false;
               break;
            }
            gchar *block = g_key_file_get_string(kf, group, "block", &e);
            gint page = e ? 0 : g_key_file_get_integer(kf, group, "page", &e);
            if (e || !block || !*block || strlen(block) >= 128 || page < 1) {
               ok = false;
            } else {
               rr_audio_route_page_block_t *p = &staged->page_blocks[index];
               g_strlcpy(p->block_id, block, sizeof(p->block_id));
               p->page_id = (unsigned)page;
               staged->page_block_count = MAX(staged->page_block_count, index + 1);
            }
            g_free(block);
            g_clear_error(&e);
            continue;
         }
         if (g_str_has_prefix(group, "sdr.")) {
            unsigned index = 0;
            if (!document_group_index(group, "sdr.", RR_AUDIO_ROUTE_MAX_SDR_SLICES, &index)) {
               ok = false;
               break;
            }
            gchar *name = g_key_file_get_string(kf, group, "name", &e);
            rr_audio_route_sdr_t *slice = NULL;
            if (!e && document_sdr_name_valid(name) && !rr_audio_route_document_sdr(staged, name, false)) {
               slice = rr_audio_route_document_sdr(staged, name, true);
            }
            if (!slice) {
               ok = false;
            }
            static const char *const allowed[] = {
               "name", "edge0", "edge1", "edge2", "x0", "y0", "x1", "y1", "x2", "y2", "x3", "y3", "frequency_source_rig", "mode_source_rig"};
            if (ok) {
               gsize key_count = 0;
               gchar **keys = g_key_file_get_keys(kf, group, &key_count, &e);
               if (e || key_count < 4 || key_count > G_N_ELEMENTS(allowed)) {
                  ok = false;
               }
               for (gsize j = 0; ok && j < key_count; j++) {
                  bool found = false;
                  for (guint k = 0; k < G_N_ELEMENTS(allowed); k++) {
                     if (!strcmp(keys[j], allowed[k])) {
                        found = true;
                        break;
                     }
                  }
                  if (!found) {
                     ok = false;
                  }
               }
               g_strfreev(keys);
               g_clear_error(&e);
            }
            if (ok && g_key_file_has_key(kf, group, "frequency_source_rig", NULL)) {
               gchar *uuid = g_key_file_get_string(kf, group, "frequency_source_rig", &e);
               if (e || !document_uuid_valid(uuid)) {
                  ok = false;
               } else {
                  g_strlcpy(slice->frequency_source_rig, uuid, sizeof(slice->frequency_source_rig));
               }
               g_free(uuid);
               g_clear_error(&e);
            }
            if (ok && g_key_file_has_key(kf, group, "mode_source_rig", NULL)) {
               gchar *uuid = g_key_file_get_string(kf, group, "mode_source_rig", &e);
               if (e || !document_uuid_valid(uuid)) {
                  ok = false;
               } else {
                  g_strlcpy(slice->mode_source_rig, uuid, sizeof(slice->mode_source_rig));
               }
               g_free(uuid);
               g_clear_error(&e);
            }
            for (unsigned edge = 0; ok && edge < 3; edge++) {
               char key[16];
               g_snprintf(key, sizeof(key), "edge%u", edge);
               slice->edges[edge] = g_key_file_get_boolean(kf, group, key, &e);
               if (e) {
                  g_clear_error(&e);
                  ok = false;
               }
            }
            for (unsigned node = 0; ok && node < RR_AUDIO_ROUTE_SDR_BLOCKS; node++) {
               char xkey[16], ykey[16];
               g_snprintf(xkey, sizeof(xkey), "x%u", node);
               g_snprintf(ykey, sizeof(ykey), "y%u", node);
               gboolean has_x = g_key_file_has_key(kf, group, xkey, NULL);
               gboolean has_y = g_key_file_has_key(kf, group, ykey, NULL);
               if (has_x != has_y) {
                  ok = false;
                  break;
               }
               if (!has_x) {
                  continue;
               }
               double x = g_key_file_get_double(kf, group, xkey, &e);
               double y = e ? 0 : g_key_file_get_double(kf, group, ykey, &e);
               if (e || !isfinite(x) || !isfinite(y) || x < 0 || y < 0 || x > 100000 || y > 100000) {
                  g_clear_error(&e);
                  ok = false;
                  break;
               }
               slice->x[node] = x;
               slice->y[node] = y;
               slice->placed[node] = true;
            }
            g_free(name);
            continue;
         }
         if (g_str_has_prefix(group, "capture.")) {
            unsigned index = 0;
            static const char *const keys[] = {"name", "rate", "channels", "x", "y", "sink_ref", "virtual_slot"};
            const bool has_ref = g_key_file_has_key(kf, group, "sink_ref", NULL);
            const bool has_virtual = g_key_file_has_key(kf, group, "virtual_slot", NULL);
            const bool has_generator = g_key_file_has_key(kf, group, "generator", NULL);
            static const char *const generator_keys[] = {"name", "rate", "channels", "x", "y", "generator"};
            if (!document_group_index(group, "capture.", RR_AUDIO_ROUTE_MAX_CAPTURES, &index) ||
                (has_virtual && !has_ref) ||
                (has_generator ? (has_ref || has_virtual ||
                   !document_group_keys(kf, group, generator_keys, G_N_ELEMENTS(generator_keys))) :
                   !document_group_keys(kf, group, keys, 5u + (has_ref ? 1u : 0u) + (has_virtual ? 1u : 0u)))) {
               ok = false;
               break;
            }
            rr_audio_route_capture_node_t *node = &staged->captures[index];
            gchar *name = g_key_file_get_string(kf, group, "name", &e);
            gint rate = 0, channels = 0;
            double x = 0., y = 0.;
            if (!e) {
               rate = g_key_file_get_integer(kf, group, "rate", &e);
            }
            if (!e) {
               channels = g_key_file_get_integer(kf, group, "channels", &e);
            }
            if (!e) {
               x = g_key_file_get_double(kf, group, "x", &e);
            }
            if (!e) {
               y = g_key_file_get_double(kf, group, "y", &e);
            }
            gint sink_ref = 0, virtual_slot = 0;
            if (!e && has_ref)
               sink_ref = g_key_file_get_integer(kf, group, "sink_ref", &e);
            if (!e && has_virtual)
               virtual_slot = g_key_file_get_integer(kf, group, "virtual_slot", &e);
            if (!e && name && strlen(name) < sizeof(node->name) && rate >= 0 && channels >= 0 &&
                sink_ref >= 0 && virtual_slot >= 0 && virtual_slot <= (int)RR_AUDIO_ROUTE_MAX_VIRTUAL_DEVICES) {
               g_strlcpy(node->name, name, sizeof(node->name));
               node->sample_rate_hz = (unsigned)rate;
               node->channels = (unsigned)channels;
               node->sink_ref = (unsigned)sink_ref;
               node->virtual_slot = (unsigned)virtual_slot;
               node->x = x;
               node->y = y;
               if (has_generator) {
                  gsize count = 0;
                  double *params = g_key_file_get_double_list(kf, group, "generator", &count, &e);
                  if (!e && params && count == G_N_ELEMENTS(node->generator_params)) {
                     node->generator_configured = true;
                     memcpy(node->generator_params, params, sizeof(node->generator_params));
                  } else {
                     ok = false;
                  }
                  g_free(params);
               }
               staged->capture_count = MAX(staged->capture_count, index + 1);
            } else {
               ok = false;
            }
            g_free(name);
            g_clear_error(&e);
            continue;
         }
         if (g_str_has_prefix(group, "capture-edge.")) {
            unsigned index = 0;
            static const char *const keys[] = {"capture_index", "source_channel", "rig_uuid", "target_channel", "gain_percent"};
            if (!document_group_index(group, "capture-edge.", RR_AUDIO_ROUTE_MAX_CAPTURE_EDGES, &index) ||
                !document_group_keys(kf, group, keys, G_N_ELEMENTS(keys))) {
               ok = false;
               break;
            }
            rr_audio_route_capture_edge_t *edge = &staged->capture_edges[index];
            gint src = -1, lane = -1, dst = -1, gain = -1;
            gchar *uuid = NULL;
            src = g_key_file_get_integer(kf, group, "capture_index", &e);
            if (!e) {
               lane = g_key_file_get_integer(kf, group, "source_channel", &e);
            }
            if (!e) {
               uuid = g_key_file_get_string(kf, group, "rig_uuid", &e);
            }
            if (!e) {
               dst = g_key_file_get_integer(kf, group, "target_channel", &e);
            }
            if (!e) {
               gain = g_key_file_get_integer(kf, group, "gain_percent", &e);
            }
            if (!e && src >= 0 && lane >= 0 && dst >= 0 && gain >= 0 && document_uuid_valid(uuid)) {
               edge->capture_index = (unsigned)src;
               edge->source_channel = (unsigned)lane;
               edge->target_channel = (unsigned)dst;
               edge->gain_percent = (unsigned)gain;
               g_strlcpy(edge->rig_uuid, uuid, sizeof(edge->rig_uuid));
               staged->capture_edge_count = MAX(staged->capture_edge_count, index + 1);
            } else {
               ok = false;
            }
            g_free(uuid);
            g_clear_error(&e);
            continue;
         }
         if (g_str_has_prefix(group, "sink.")) {
            unsigned index = 0;
            static const char *const keys[] = {"name", "rate", "channels", "x", "y"};
            if (!document_group_index(group, "sink.", RR_AUDIO_ROUTE_MAX_SINKS, &index) || !document_group_keys(kf, group, keys, G_N_ELEMENTS(keys))) {
               ok = false;
               break;
            }
            rr_audio_route_sink_node_t *node = &staged->sinks[index];
            gchar *name = g_key_file_get_string(kf, group, "name", &e);
            gint rate = 0, channels = 0;
            double x = 0, y = 0;
            if (!e) {
               rate = g_key_file_get_integer(kf, group, "rate", &e);
            }
            if (!e) {
               channels = g_key_file_get_integer(kf, group, "channels", &e);
            }
            if (!e) {
               x = g_key_file_get_double(kf, group, "x", &e);
            }
            if (!e) {
               y = g_key_file_get_double(kf, group, "y", &e);
            }
            if (!e && name && strlen(name) < sizeof(node->name) && rate > 0 && channels > 0) {
               g_strlcpy(node->name, name, sizeof(node->name));
               node->sample_rate_hz = (unsigned)rate;
               node->channels = (unsigned)channels;
               node->x = x;
               node->y = y;
               staged->sink_count = MAX(staged->sink_count, index + 1);
            } else {
               ok = false;
            }
            g_free(name);
            g_clear_error(&e);
            continue;
         }
         if (g_str_has_prefix(group, "sink-edge.")) {
            unsigned index = 0;
            static const char *const keys[] = {"rig_uuid", "source_channel", "sink_index", "sink_channel", "gain_percent"};
            if (!document_group_index(group, "sink-edge.", RR_AUDIO_ROUTE_MAX_SINK_EDGES, &index) ||
                !document_group_keys(kf, group, keys, G_N_ELEMENTS(keys))) {
               ok = false;
               break;
            }
            rr_audio_route_sink_edge_t *edge = &staged->sink_edges[index];
            gchar *uuid = g_key_file_get_string(kf, group, "rig_uuid", &e);
            gint source = -1, sink = -1, channel = -1, gain = -1;
            if (!e) {
               source = g_key_file_get_integer(kf, group, "source_channel", &e);
            }
            if (!e) {
               sink = g_key_file_get_integer(kf, group, "sink_index", &e);
            }
            if (!e) {
               channel = g_key_file_get_integer(kf, group, "sink_channel", &e);
            }
            if (!e) {
               gain = g_key_file_get_integer(kf, group, "gain_percent", &e);
            }
            if (!e && document_uuid_valid(uuid) && source >= 0 && sink >= 0 && channel >= 0 && gain >= 0) {
               g_strlcpy(edge->rig_uuid, uuid, sizeof(edge->rig_uuid));
               edge->source_channel = (unsigned)source;
               edge->sink_index = (unsigned)sink;
               edge->sink_channel = (unsigned)channel;
               edge->gain_percent = (unsigned)gain;
               staged->sink_edge_count = MAX(staged->sink_edge_count, index + 1);
            } else {
               ok = false;
            }
            g_free(uuid);
            g_clear_error(&e);
            continue;
         }
         if (g_str_has_prefix(group, "modem.")) {
            const char *index = group + 6;
            char *end = NULL;
            guint64 ordinal = g_ascii_strtoull(index, &end, 10);
            if (end == index || *end || ordinal >= RR_AUDIO_ROUTE_MAX_MODEMS || staged->modem_count >= RR_AUDIO_ROUTE_MAX_MODEMS) {
               ok = false;
               break;
            }
            gsize key_count = 0;
            gchar **keys = g_key_file_get_keys(kf, group, &key_count, &e);
            const gboolean has_x = g_key_file_has_key(kf, group, "x", NULL);
            const gboolean has_y = g_key_file_has_key(kf, group, "y", NULL);
            const gboolean has_inherit = g_key_file_has_key(kf, group, "inherit_routing", NULL);
            const gboolean has_hq = g_key_file_has_key(kf, group, "hq_input", NULL);
            bool fields_valid = !e && has_x == has_y && key_count == (has_x ? 6u : 4u) + (has_inherit ? 1u : 0u) + (has_hq ? 1u : 0u);
            const char *allowed[] = {"rig_uuid", "name", "network", "playback", "inherit_routing", "hq_input", "x", "y"};
            for (gsize j = 0; fields_valid && j < key_count; j++) {
               bool known = false;
               for (guint k = 0; k < G_N_ELEMENTS(allowed); k++) {
                  if (!strcmp(keys[j], allowed[k])) {
                     known = true;
                     break;
                  }
               }
               if (!known) {
                  fields_valid = false;
               }
            }
            g_strfreev(keys);
            if (!fields_valid) {
               g_clear_error(&e);
               ok = false;
               break;
            }
            gchar *uuid = g_key_file_get_string(kf, group, "rig_uuid", &e);
            gchar *name = NULL;
            gboolean network = FALSE, playback = FALSE, inherit = FALSE, hq = TRUE;
            double x = 0., y = 0.;
            if (!e) {
               name = g_key_file_get_string(kf, group, "name", &e);
            }
            if (!e) {
               network = g_key_file_get_boolean(kf, group, "network", &e);
            }
            if (!e) {
               playback = g_key_file_get_boolean(kf, group, "playback", &e);
            }
            if (!e && has_inherit) {
               inherit = g_key_file_get_boolean(kf, group, "inherit_routing", &e);
            }
            if (!e && has_hq) {
               hq = g_key_file_get_boolean(kf, group, "hq_input", &e);
            }
            if (!e && has_x) {
               x = g_key_file_get_double(kf, group, "x", &e);
            }
            if (!e && has_y) {
               y = g_key_file_get_double(kf, group, "y", &e);
            }
            rr_audio_route_modem_t *modem = NULL;
            if (!e && (!has_x || (isfinite(x) && isfinite(y) && x >= 0. && y >= 0. && x <= 100000. && y <= 100000.)) && document_uuid_valid(uuid) &&
                document_modem_name_valid(name) && !rr_audio_route_document_modem(staged, uuid, name, false)) {
               modem = rr_audio_route_document_modem(staged, uuid, name, true);
            }
            if (modem) {
               modem->network = network;
               modem->playback = playback;
               modem->hq_input = hq;
               modem->inherit_routing = inherit;
               modem->placed = has_x;
               modem->x = x;
               modem->y = y;
            } else {
               ok = false;
            }
            g_free(uuid);
            g_free(name);
            g_clear_error(&e);
            continue;
         }
         if (!g_str_has_prefix(group, "rig.") || !document_uuid_valid(group + 4) || !document_keys_valid(kf, group, false)) {
            ok = false;
            break;
         }
         rr_audio_route_rig_t *rig = rr_audio_route_document_ensure(staged, group + 4);
         if (!rig || !document_read_state(kf, group, &rig->state) || !document_read_device(kf, group, "capture_device", rig->capture_device) ||
             !document_read_device(kf, group, "playback_device", rig->playback_device) ||
             !document_read_endpoint(kf, group, "source_endpoint", rig->source_endpoint) ||
             !document_read_endpoint(kf, group, "sink_endpoint", rig->sink_endpoint)) {
            ok = false;
            break;
         }
         if (g_key_file_has_key(kf, group, "rtp_enabled", NULL)) {
            rig->rtp_enabled = g_key_file_get_boolean(kf, group, "rtp_enabled", &e);
            if (e) {
               g_clear_error(&e);
               ok = false;
               break;
            }
         }
         if (g_key_file_has_key(kf, group, "frequency_source_rig", NULL)) {
            gchar *source = g_key_file_get_string(kf, group, "frequency_source_rig", &e);
            if (e || !document_uuid_valid(source) || !strcmp(source, rig->uuid)) {
               ok = false;
            } else {
               g_strlcpy(rig->frequency_source_rig, source, sizeof(rig->frequency_source_rig));
            }
            g_free(source);
            g_clear_error(&e);
            if (!ok) {
               break;
            }
         }
         if (g_key_file_has_key(kf, group, "mode_source_rig", NULL)) {
            gchar *source = g_key_file_get_string(kf, group, "mode_source_rig", &e);
            if (e || !document_uuid_valid(source) || !strcmp(source, rig->uuid)) {
               ok = false;
            } else {
               g_strlcpy(rig->mode_source_rig, source, sizeof(rig->mode_source_rig));
            }
            g_free(source);
            g_clear_error(&e);
            if (!ok) {
               break;
            }
         }
         if (g_key_file_has_key(kf, group, "key_source", NULL)) {
            gchar *source = g_key_file_get_string(kf, group, "key_source", &e);
            if (e || !source || strlen(source) >= sizeof(rig->key_source)) {
               ok = false;
            } else {
               g_strlcpy(rig->key_source, source, sizeof(rig->key_source));
            }
            g_free(source);
            g_clear_error(&e);
            if (!ok) {
               break;
            }
         }
         if (g_key_file_has_key(kf, group, "capture_channel", NULL)) {
            gint side = g_key_file_get_integer(kf, group, "capture_channel", &e);
            if (e || side < 0 || side > 1) {
               g_clear_error(&e);
               ok = false;
               break;
            }
            rig->capture_channel = (unsigned)side + 1;
         }
         const gboolean layout = g_key_file_has_key(kf, group, "playback_channels", NULL);
         const gboolean left = g_key_file_has_key(kf, group, "playback_left_channel", NULL);
         const gboolean right = g_key_file_has_key(kf, group, "playback_right_channel", NULL);
         if (left != layout || right != layout) {
            ok = false;
            break;
         }
         if (layout) {
            gint channels = g_key_file_get_integer(kf, group, "playback_channels", &e);
            gint channel_left = 0, channel_right = 0;
            if (!e) {
               channel_left = g_key_file_get_integer(kf, group, "playback_left_channel", &e);
            }
            if (!e) {
               channel_right = g_key_file_get_integer(kf, group, "playback_right_channel", &e);
            }
            if (e || (channels != 2 && channels != 4 && channels != 6 && channels != 8) || channel_left < 0 || channel_right < 0 || channel_left >= channels ||
                channel_right >= channels) {
               g_clear_error(&e);
               ok = false;
               break;
            }
            rig->playback_channels = (unsigned)channels;
            rig->playback_left_channel = (unsigned)channel_left;
            rig->playback_right_channel = (unsigned)channel_right;
         }
      }
      g_strfreev(groups);
      if (ok) {
         failure_phase = "cross-reference or page/cable validation";
         failed_group[0] = 0;
      }
      if (ok && g_key_file_has_key(kf, "audio-routing", "next-page-id", NULL)) {
         gint next = g_key_file_get_integer(kf, "audio-routing", "next-page-id", &e);
         if (e || next < 2) {
            ok = false;
         } else {
            staged->next_page_id = (unsigned)next;
         }
         g_clear_error(&e);
      }
      /* Group order is display order; page 1 remains the default ID even
       * when it is not first. Old documents without page groups still work. */
      unsigned order[RR_AUDIO_ROUTE_MAX_PAGES];
      size_t order_count = 0, group_count = 0;
      gchar **page_groups = g_key_file_get_groups(kf, &group_count);
      for (size_t i = 0; ok && i < group_count; i++) {
         unsigned id = 0;
         if (g_str_has_prefix(page_groups[i], "page.") &&
             document_group_index(page_groups[i], "page.", UINT_MAX, &id)) {
            if (order_count >= RR_AUDIO_ROUTE_MAX_PAGES) {
               ok = false;
               break;
            }
            order[order_count++] = id;
         }
      }
      g_strfreev(page_groups);
      if (ok && order_count == staged->page_count) {
         ok = rr_audio_route_pages_reorder(staged, order, order_count);
      }
      for (unsigned i = 0; ok && i < staged->page_count; i++) {
         if (!staged->pages[i].id) {
            ok = false;
            break;
         }
         for (unsigned j = 0; j < i; j++) {
            if (staged->pages[j].id == staged->pages[i].id) {
               ok = false;
            }
         }
         if (staged->pages[i].id >= staged->next_page_id) {
            staged->next_page_id = staged->pages[i].id + 1;
         }
      }
      for (unsigned i = 0; ok && i < staged->trunk_count; i++) {
         const rr_audio_route_trunk_t *t = &staged->trunks[i];
         if (!*t->id || !audio_trunk_label_valid(t->label) ||
             !audio_page_is_routing(staged, t->page[0]) || !audio_page_is_routing(staged, t->page[1]) ||
             (t->compound_page && (t->compound_page!=t->page[1] ||
               t->page[0]==t->page[1] || t->compound_shape>11)) ||
             t->face_control_count>RR_AUDIO_ROUTE_COMPOUND_MAX_CONTROLS ||
             (!t->compound_page && t->face_control_count) ||
           t->switch_mode > 2u || (t->switch_mode && t->compound_page) ||
           (t->switch_selected > RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS ||
            (t->switch_mode && t->switch_selected > t->circuits)) ||
           (t->switch_cv_source[0] && (!t->switch_mode ||
              t->switch_cv_face>1u ||
              !memchr(t->switch_cv_source,0,sizeof(t->switch_cv_source)))) ||
           (t->switch_rate_hz && t->switch_rate_hz!=16000u &&
              t->switch_rate_hz!=44100u && t->switch_rate_hz!=48000u) ||
           (t->switch_mode && t->switch_common_face>1u) ||
           (t->switch_common_node[0] &&
              (!t->switch_mode ||
               !memchr(t->switch_common_node,0,sizeof(t->switch_common_node))))) {
            if (error && error_size)
               g_snprintf(error, error_size, "Invalid PCM graph (trunk %u: invalid id, label or page)", i);
            ok = false;
            break;
         }
         for (unsigned j = 0; j < i; j++) {
            if (!strcmp(t->id, staged->trunks[j].id)) {
               if (error && error_size)
                  g_snprintf(error, error_size, "Invalid PCM graph (trunk %u: duplicate id '%s')", i, t->id);
               ok = false;
               break;
            }
         }
         for (unsigned k=0;ok && k<t->face_control_count;k++) {
            const rr_audio_route_face_control_t *ctl=&t->face_controls[k];
            if (!audio_compound_face_valid(ctl)) ok=false;
            for (unsigned j=0;ok && j<k;j++)
               if (!strcmp(ctl->id,t->face_controls[j].id)) ok=false;
         }
         for (unsigned k = 0; ok && k < t->circuits; k++) {
            const rr_audio_route_trunk_circuit_t *ch = &t->channel[k];
            if (ch->direction < 1 || ch->direction > 2 || ch->type < 1 || ch->type > 7) {
               if (error && error_size)
                  g_snprintf(error, error_size, "Invalid PCM graph (trunk %u circuit %u: invalid direction or signal type)", i, k);
               ok = false;
               break;
            }
            const unsigned incoming = ch->direction == 1 ? 0u : 1u;
            const unsigned outgoing = 1u - incoming;
            if (t->switch_mode &&
                (ch->type!=3u /* PCM */ ||
                 (t->switch_mode==1u &&
                  outgoing!=t->switch_common_face) ||
                 (t->switch_mode==2u &&
                  incoming!=t->switch_common_face) ||
                 (t->switch_mode==1u &&
                  (t->switch_common_node[0]?
                    (strcmp(ch->destination,t->switch_common_node) ||
                     ch->destination_pin!=t->switch_common_pin):
                    ch->destination[0]!=0)) ||
                 (t->switch_mode==2u &&
                  (t->switch_common_node[0]?
                    (strcmp(ch->source,t->switch_common_node) ||
                     ch->source_pin!=t->switch_common_pin):
                    ch->source[0]!=0)))) {
               if(error && error_size)
                  g_snprintf(error,error_size,
                     "Invalid PCM graph (selector %u circuit %u common socket mismatch)",
                     i,k);
               ok=false;
               break;
            }
            /* Every physical cable terminates on its own page. The
             * unpainted peer link is the ONLY inter-page segment. */
            if (ch->source[0]) {
               const unsigned actual = rr_audio_route_page_of(staged, ch->source);
               if (actual != t->page[incoming]) {
                  if (error && error_size)
                     g_snprintf(error, error_size,
                                "Invalid PCM graph (trunk %u circuit %u: source '%s' on page %u, expected page %u)",
                                i, k, ch->source, actual, t->page[incoming]);
                  ok = false;
                  break;
               }
            }
            if (ch->destination[0]) {
               const unsigned actual = rr_audio_route_page_of(staged, ch->destination);
               if (actual != t->page[outgoing]) {
                  if (error && error_size)
                     g_snprintf(error, error_size,
                                "Invalid PCM graph (trunk %u circuit %u: destination '%s' on page %u, expected page %u)",
                                i, k, ch->destination, actual, t->page[outgoing]);
                  ok = false;
                  break;
               }
            }
         }
      }
      for (unsigned i = 0; ok && i < staged->page_block_count; i++) {
         rr_audio_route_page_block_t *p = &staged->page_blocks[i];
         if (!*p->block_id || !audio_block_page_compatible(staged,p->block_id,p->page_id)) {
            ok = false;
         }
         for (unsigned j = 0; j < i; j++) {
            if (!strcmp(p->block_id, staged->page_blocks[j].block_id)) {
               ok = false;
            }
         }
      }
      /* Schema 7 requires an explicit graph-owned sound-card block for
       * each playback sink. Never create phantom cards from old layout. */
      if (ok) {
         for (unsigned n = 0; n < staged->sink_count; n++) {
            bool found = false;
            for (unsigned i = 0; i < staged->capture_count; i++) {
               if (staged->captures[i].sink_ref == n + 1) {
                  found = true;
                  break;
               }
            }
            if (!found) {
               ok = false;
               failure_phase = "playback sink lacks an explicit sound-card block";
               break;
            }
         }
      }
      if (ok) {
         for (unsigned i = 0; i < staged->sink_count; i++) {
            if (!document_sink_node_valid(&staged->sinks[i])) {
               ok = false;
               break;
            }
            for (unsigned j = 0; j < i; j++) {
               if (!strcmp(staged->sinks[i].name, staged->sinks[j].name)) {
                  ok = false;
                  break;
               }
            }
            if (!ok) {
               break;
            }
         }
         for (unsigned i = 0; i < staged->sink_edge_count && ok; i++) {
            const rr_audio_route_sink_edge_t *edge = &staged->sink_edges[i];
            if (!document_sink_edge_valid(staged, edge)) {
               ok = false;
               break;
            }
            for (unsigned j = 0; j < i; j++) {
               const rr_audio_route_sink_edge_t *prior = &staged->sink_edges[j];
               if (!strcmp(edge->rig_uuid, prior->rig_uuid) && edge->source_channel == prior->source_channel && edge->sink_index == prior->sink_index &&
                   edge->sink_channel == prior->sink_channel) {
                  ok = false;
                  break;
               }
            }
         }
      }
      if (ok) {
         for (unsigned i = 0; i < staged->capture_count && ok; i++) {
            if (!document_capture_node_valid(staged, &staged->captures[i])) {
               ok = false;
               break;
            }
            for (unsigned j = 0; j < i; j++) {
               if ((staged->captures[i].name[0] && !strcmp(staged->captures[i].name, staged->captures[j].name)) ||
                   (staged->captures[i].sink_ref && staged->captures[i].sink_ref == staged->captures[j].sink_ref)) {
                  ok = false;
               }
            }
         }
         for (unsigned i = 0; i < staged->capture_edge_count && ok; i++) {
            const rr_audio_route_capture_edge_t *edge = &staged->capture_edges[i];
            if (!document_capture_edge_valid(staged, edge)) {
               ok = false;
               break;
            }
            for (unsigned j = 0; j < i; j++) {
               const rr_audio_route_capture_edge_t *old = &staged->capture_edges[j];
               if (edge->capture_index == old->capture_index && edge->source_channel == old->source_channel &&
                   !g_ascii_strcasecmp(edge->rig_uuid, old->rig_uuid) && edge->target_channel == old->target_channel) {
                  ok = false;
               }
            }
         }
      }
      if (ok) {
         for (unsigned i = 0; ok && i < staged->rig_count; i++) {
            rr_audio_route_rig_t *rig = &staged->rigs[i];
            char group[80];
            g_snprintf(group, sizeof(group), "rig.%s", rig->uuid);
            for (unsigned p = 0; p < RR_AUDIO_ROUTE_RIG_BLOCKS; p++) {
               char xkey[24], ykey[24];
               g_snprintf(xkey, sizeof(xkey), "x%u", p);
               g_snprintf(ykey, sizeof(ykey), "y%u", p);
               gboolean x = g_key_file_has_key(kf, group, xkey, NULL);
               gboolean y = g_key_file_has_key(kf, group, ykey, NULL);
               if (x != y) {
                  ok = false;
                  break;
               }
               if (!x) {
                  continue;
               }
               rig->x[p] = g_key_file_get_double(kf, group, xkey, &e);
               if (!e) {
                  rig->y[p] = g_key_file_get_double(kf, group, ykey, &e);
               }
               if (e || !isfinite(rig->x[p]) || !isfinite(rig->y[p]) || rig->x[p] < 0. || rig->y[p] < 0. || rig->x[p] > 100000. || rig->y[p] > 100000.) {
                  g_clear_error(&e);
                  ok = false;
                  break;
               }
               rig->placed[p] = true;
            }
         }
      }
   }
   if (ok && !document_vfo_controls_acyclic(staged)) {
      ok = false;
   }
   for (unsigned i = 0; ok && i < staged->rig_count; i++) {
      ok = rr_audio_route_key_source_valid(staged, staged->rigs[i].key_source);
   }
   /* Catalog references are resolved only after the full snapshot has
    * been parsed: GKeyFile section order does not guarantee that the
    * compound catalog precedes each addon.N definition reference. */
   if(ok && (staged->addon_count || staged->ic_link_count)) {
      rr_compound_catalog_t *catalog=staged->compound_catalog[0] ?
         rr_compound_catalog_parse(staged->compound_catalog,error,error_size):NULL;
      for(unsigned i=0;i<staged->addon_count;i++) {
         const rr_audio_route_addon_t *node=&staged->addons[i];
         if(strcmp(node->plugin_id,RR_AUDIO_ROUTE_IC_PLUGIN)) continue;
         const char *id=rr_audio_route_compound_instance_definition(node);
         if(!id || !catalog || !rr_compound_catalog_graph(catalog,id)) {
            if(error && error_size)
               g_snprintf(error,error_size,
                  "IC %s references a missing or invalid compound definition",node->id);
            ok=false;
            break;
         }
      }
      for(unsigned i=0;ok && i<staged->ic_link_count;i++)
         ok=ic_link_validate(staged,catalog,&staged->ic_links[i],
                             error,error_size);
      for(unsigned i=0;ok && i<staged->ic_link_count;i++)
         for(unsigned j=0;j<i;j++) {
            const rr_audio_route_ic_link_t *a=&staged->ic_links[i];
            const rr_audio_route_ic_link_t *b=&staged->ic_links[j];
            if(!strcmp(a->source,b->source) &&
               !strcmp(a->source_pin,b->source_pin) &&
               !strcmp(a->target,b->target) &&
               !strcmp(a->target_pin,b->target_pin)) ok=false;
         }
      rr_compound_catalog_free(catalog);
   }
   if (ok) {
      *out = *staged;
   }
   g_free(staged);
done:
   if (!ok && error && error_size && !error[0]) {
      g_snprintf(error, error_size, "Invalid PCM graph (%s%s%s)",
         failure_phase, failed_group[0] ? ": " : "", failed_group);
   }
   g_key_file_unref(kf);
   return ok;
}

/* There is one scratch buffer per PCM callback thread. No static shared PCM
 * buffer, and both branches can be processed without overwriting source. */
static void scratch_free(gpointer ptr) {
   if (ptr) {
      g_byte_array_unref(ptr);
   }
}
static GPrivate scratch = G_PRIVATE_INIT(scratch_free);
const void *rr_audio_route_pcm_gain(const void *pcm, size_t bytes, unsigned gain_percent) {
   if (!pcm || gain_percent > 200 || (bytes & 1u)) {
      return NULL;
   }
   if (gain_percent == 100 || !bytes) {
      return pcm;
   }
   GByteArray *buffer = g_private_get(&scratch);
   if (!buffer) {
      buffer = g_byte_array_new();
      g_private_set(&scratch, buffer);
   }
   if (!buffer) {
      return NULL;
   }
   g_byte_array_set_size(buffer, bytes);
   const int16_t *src = pcm;
   int16_t *dst = (int16_t *)buffer->data;
   for (size_t i = 0; i < bytes / sizeof(int16_t); i++) {
      int32_t value = (int32_t)src[i] * (int32_t)gain_percent / 100;
      dst[i] = (int16_t)CLAMP(value, -32768, 32767);
   }
   return buffer->data;
}

bool rr_audio_route_document_provision_rig(rr_audio_route_document_t *doc, const char *rig_uuid, const char *alias, unsigned *page_id) {
   return rr_audio_route_document_provision_rig_on_page(doc, rig_uuid, alias, 1, page_id);
}
