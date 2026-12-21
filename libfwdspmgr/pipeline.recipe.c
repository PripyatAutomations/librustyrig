// SPDX-License-Identifier: GPL-2.0-only
#include <libfwdspmgr/pipeline.recipe.h>
#include <glib.h>
#include <string.h>
#ifdef __linux__
#include <unistd.h>
#endif
/* GStreamer fallback streams should identify their owning DSP endpoint in
 * Pulse/PipeWire monitors just like the RustyAxe native streams. */
static gboolean recipe_server_process(void) {
#ifdef __linux__
   char binary[256];
   ssize_t size = readlink("/proc/self/exe", binary, sizeof(binary) - 1);
   if (size > 0) {
      binary[size] = 0;
      const char *base = strrchr(binary, '/');
      base = base ? base + 1 : binary;
      if (!strcmp(base, "rrserver")) {
         return TRUE;
      }
      if (!strcmp(base, "rrclient")) {
         return FALSE;
      }
   }
#endif
   const char *name = g_get_prgname();
   return name && strstr(name, "rrserver") != NULL;
}

/* Restrict inputs to bounded integer rates and escaped device identifiers. Gst's launch string parser must never treat the device as pipeline syntax. */
static char *device_argument(const char *device) {
   if (!device || !*device || !strcmp(device, "default")) {
      /* GStreamer uses the PulseAudio server's default when the property
       * is absent. "default" is not necessarily a real PA sink name. */
      return g_strdup("");
   }

   if (strlen(device) > 255 || !g_utf8_validate(device, -1, NULL)) {
      return NULL;
   }
   GString *quoted = g_string_new("device=\"");

   for (const char *p = device; *p; p++) {
      if (*p == '\\' || *p == '"') {
         g_string_append_c(quoted, '\\');
      }

      if ((unsigned char)*p < 0x20 || (unsigned char)*p == 0x7f) {
         g_string_free(quoted, TRUE);

         return NULL;
      }
      g_string_append_c(quoted, *p);
   }

   g_string_append_c(quoted, '"');

   return g_string_free(quoted, FALSE);
}

char *rr_pipeline_recipe_compile(const rr_pipeline_recipe_t *recipe) {
   if (!recipe ||
       (recipe->backend != RR_PIPELINE_BACKEND_PULSE && recipe->backend != RR_PIPELINE_BACKEND_ALSA && recipe->backend != RR_PIPELINE_BACKEND_COREAUDIO) ||
       (recipe->device_rate_hz != 44100 && recipe->device_rate_hz != 48000)) {
      return NULL;
   }
   const bool capture_mono = recipe->endpoint == RR_PIPELINE_CAPTURE_MONO;
   const bool capture_hq = recipe->endpoint == RR_PIPELINE_CAPTURE_STEREO;
   const bool capture_native_mono = recipe->endpoint == RR_PIPELINE_CAPTURE_NATIVE_MONO;
   const bool capture = capture_mono || capture_hq || capture_native_mono;

   const bool multichannel = recipe->endpoint == RR_PIPELINE_PLAYBACK_MULTICHANNEL;
   if (!capture && recipe->endpoint != RR_PIPELINE_PLAYBACK_STEREO && !multichannel) {
      return NULL;
   }
   if (multichannel && recipe->channels != 4 && recipe->channels != 6 && recipe->channels != 8) {
      return NULL;
   }

   if (recipe->pcm_rate_hz != (capture_mono ? 16000u : recipe->device_rate_hz)) {
      return NULL;
   }
   const bool coreaudio = recipe->backend == RR_PIPELINE_BACKEND_COREAUDIO;
   /* osxaudio's device property is an integer AudioDeviceID; zero means
    * the default. Never pass Pulse/ALSA device names to CoreAudio. */
   if (coreaudio && recipe->device && *recipe->device && strcmp(recipe->device, "default")) {
      size_t len = strlen(recipe->device);
      if (len > 10) {
         return NULL;
      }
      for (const char *p = recipe->device; *p; p++) {
         if (*p < '0' || *p > '9') {
            return NULL;
         }
      }
      if (g_ascii_strtoull(recipe->device, NULL, 10) > G_MAXINT) {
         return NULL;
      }
   }
   char *device =
      coreaudio ? ((!recipe->device || !*recipe->device || !strcmp(recipe->device, "default")) ? g_strdup("") : g_strdup_printf("device=%s", recipe->device))
                : device_argument(recipe->device);

   if (!device) {
      return NULL;
   }
   char *description;
   const bool alsa = recipe->backend == RR_PIPELINE_BACKEND_ALSA;
   const char *source = coreaudio ? "osxaudiosrc" : alsa ? "alsasrc" : "pulsesrc";
   const char *sink = coreaudio ? "osxaudiosink" : alsa ? "alsasink" : "pulsesink";
   const gboolean server = recipe_server_process();
   const char *source_properties = (alsa || coreaudio) ? "do-timestamp=true"
                                   : server            ? "client-name=rrserver-dsp0 do-timestamp=true"
                                                       : "client-name=rrclient-dsp0 do-timestamp=true";
   const char *sink_properties = (alsa || coreaudio) ? "sync=false" : server ? "client-name=rrserver-dsp0 sync=false" : "client-name=rrclient-dsp0 sync=false";

   if (capture) {
      /* Native mono and stereo capture deliver device-rate PCM; consumers
       * requiring 16k must use graph-owned SRC, not a hidden pipeline stage.
       * Legacy CAPTURE_MONO still provides 16k for saved pipelines. */
      description = g_strdup_printf("%s %s name=processor-mic %s ! "
                                    "audioconvert ! capsfilter name=processor-device-caps caps=audio/x-raw ! "
                                    "audioresample ! audio/x-raw,format=S16LE,rate=%u,channels=%u,layout=interleaved ! "
                                    "queue max-size-buffers=8 max-size-time=100000000 leaky=downstream ! "
                                    "appsink name=processor-sink emit-signals=false sync=false max-buffers=5 drop=true",
                                    source, device, source_properties, recipe->pcm_rate_hz, capture_hq ? 2u : 1u);
   } else if (multichannel) {
      /* Canonical GStreamer channel positions, pinned on BOTH sides of the
       * converter: FL FR RL RR (4), FL FR FC LFE RL RR (6), and
       * FL FR FC LFE RL RR SL SR (8). Do not fold independent sources
       * into stereo before they reach the physical sound card. */
      const char *mask = recipe->channels == 4 ? "0x33" : recipe->channels == 6 ? "0x3f" : "0xff";
      description = g_strdup_printf("appsrc name=processor-src is-live=true format=time do-timestamp=true "
                                    "caps=audio/x-raw,format=S16LE,rate=%u,channels=%u,channel-mask=(bitmask)%s,layout=interleaved ! "
                                    "queue max-size-buffers=8 max-size-time=100000000 leaky=downstream ! "
                                    "volume name=processor-vol ! audioconvert ! audioresample ! "
                                    "capsfilter name=processor-device-caps caps=audio/x-raw,rate=%u,channels=%u,channel-mask=(bitmask)%s ! "
                                    "%s %s name=processor-speaker %s",
                                    recipe->pcm_rate_hz, recipe->channels, mask, recipe->device_rate_hz, recipe->channels, mask, sink, device, sink_properties);
   } else {
      description = g_strdup_printf("appsrc name=processor-src is-live=true format=time do-timestamp=true "
                                    "caps=audio/x-raw,format=S16LE,rate=%u,channels=2,layout=interleaved ! "
                                    "queue max-size-buffers=8 max-size-time=100000000 leaky=downstream ! "
                                    "volume name=processor-vol ! audioconvert ! audioresample ! "
                                    "capsfilter name=processor-device-caps caps=audio/x-raw,rate=%u ! "
                                    "%s %s name=processor-speaker %s",
                                    recipe->pcm_rate_hz, recipe->device_rate_hz, sink, device, sink_properties);
   }
   g_free(device);

   return description;
}


/* Pure lowering of a typed, single-island GStreamer subgraph. No pipeline
 * starts here; the host validates element availability and activates a new
 * worker transactionally. Stage one refuses fanout rather than inventing
 * tee/queue or implicit conversion nodes. */
static void graph_recipe_error(char *dst, size_t cap, const char *message) {
   if (dst && cap) g_strlcpy(dst, message, cap);
}

static gboolean graph_recipe_token(const char *value, gboolean allow_dash) {
   if (!value || !*value || strlen(value) > 95 ||
       !g_ascii_isalpha(*value)) return FALSE;
   for (const unsigned char *p = (const unsigned char *)value; *p; p++) {
      if (!g_ascii_isalnum(*p) && *p != '_' && !(allow_dash && *p == '-'))
         return FALSE;
   }
   return TRUE;
}

static gboolean graph_recipe_safe_value(const char *value) {
   if (!value || strlen(value) > 1024 ||
       !g_utf8_validate(value, -1, NULL)) return FALSE;
   for (const unsigned char *p = (const unsigned char *)value; *p; p++) {
      if (*p < 0x20 || *p == 0x7f) return FALSE;
   }
   return TRUE;
}

char *rr_pipeline_graph_recipe_compile(const rr_pipeline_graph_recipe_t *graph,
                                       char *error, size_t error_capacity) {
   if (error && error_capacity) *error = '\0';
   if (!graph || !graph->elements || !graph->element_count ||
       graph->element_count > 128 || (graph->edge_count && !graph->edges)) {
      graph_recipe_error(error, error_capacity, "Invalid pipeline graph or node count");
      return NULL;
   }
   const size_t n = graph->element_count;
   if (graph->edge_count != n - 1) {
      graph_recipe_error(error, error_capacity, "Only a connected linear pipeline is supported; branch with explicit tee in a later compiler version");
      return NULL;
   }
   unsigned incoming[128] = {0}, outgoing[128] = {0}, next[128];
   for (size_t i = 0; i < n; i++) {
      const rr_pipeline_graph_element_t *node = &graph->elements[i];
      next[i] = 128;
      if (!graph_recipe_token(node->id, FALSE) ||
          !graph_recipe_token(node->factory, TRUE) ||
          (node->property_count && !node->properties) ||
          node->property_count > 64 ||
          (node->input_rate_hz && node->input_rate_hz != 16000 &&
           node->input_rate_hz != 44100 && node->input_rate_hz != 48000) ||
          (node->output_rate_hz && node->output_rate_hz != 16000 &&
           node->output_rate_hz != 44100 && node->output_rate_hz != 48000)) {
         graph_recipe_error(error, error_capacity, "Invalid node identity, factory, properties or PCM rate");
         return NULL;
      }
      for (size_t j = 0; j < i; j++) {
         if (!strcmp(node->id, graph->elements[j].id)) {
            graph_recipe_error(error, error_capacity, "Duplicate element identity");
            return NULL;
         }
      }
      for (size_t k = 0; k < node->property_count; k++) {
         const rr_pipeline_property_t *property = &node->properties[k];
         if (!graph_recipe_token(property->key, TRUE) ||
             !strcmp(property->key, "name") ||
             !graph_recipe_safe_value(property->value)) {
            graph_recipe_error(error, error_capacity, "Invalid property name or value");
            return NULL;
         }
         for (size_t j = 0; j < k; j++) {
            if (!strcmp(property->key, node->properties[j].key)) {
               graph_recipe_error(error, error_capacity, "Duplicate element property");
               return NULL;
            }
         }
      }
   }
   for (size_t i = 0; i < graph->edge_count; i++) {
      const rr_pipeline_graph_edge_t *edge = &graph->edges[i];
      if (edge->source >= n || edge->target >= n ||
          edge->source == edge->target ||
          ++outgoing[edge->source] > 1 ||
          ++incoming[edge->target] > 1) {
         graph_recipe_error(error, error_capacity, "Invalid edge or unsupported fanout/fanin");
         return NULL;
      }
      const rr_pipeline_graph_element_t *src = &graph->elements[edge->source];
      const rr_pipeline_graph_element_t *dst = &graph->elements[edge->target];
      if (src->output_rate_hz && dst->input_rate_hz &&
          src->output_rate_hz != dst->input_rate_hz) {
         graph_recipe_error(error, error_capacity, "PCM rate mismatch: add a typed resampler node explicitly");
         return NULL;
      }
      next[edge->source] = edge->target;
   }
   size_t first = n, roots = 0;
   for (size_t i = 0; i < n; i++)
      if (!incoming[i]) {
         first = i;
         roots++;
      }
   if (roots != 1) {
      graph_recipe_error(error, error_capacity, "Disconnected or cyclic GStreamer graph");
      return NULL;
   }
   GString *result = g_string_new(NULL);
   unsigned seen[128] = {0};
   size_t cursor = first, count = 0;
   while (cursor < n && !seen[cursor] && count < n) {
      const rr_pipeline_graph_element_t *node = &graph->elements[cursor];
      seen[cursor] = 1;
      if (count) g_string_append(result, " ! ");
      g_string_append_printf(result, "%s name=%s", node->factory, node->id);
      for (size_t j = 0; j < node->property_count; j++) {
         const rr_pipeline_property_t *p = &node->properties[j];
         char *quoted = g_strescape(p->value, NULL);
         g_string_append_printf(result, " %s=\"%s\"", p->key, quoted);
         g_free(quoted);
      }
      count++;
      cursor = next[cursor];
   }
   if (count != n || cursor < n) {
      graph_recipe_error(error, error_capacity, "Disconnected or cyclic GStreamer graph");
      g_string_free(result, TRUE);
      return NULL;
   }
   return g_string_free(result, FALSE);
}
