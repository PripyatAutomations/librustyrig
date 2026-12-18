// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <string.h>
#include <glib.h>
#include <libfwdspmgr/pipeline.recipe.h>

int main(void) {
   rr_pipeline_recipe_t in = {.endpoint = RR_PIPELINE_CAPTURE_MONO,
                              .device_rate_hz = 48000,
                              .pcm_rate_hz = 16000,
                              .channels = 0,
                              .device = "default",
                              .backend = RR_PIPELINE_BACKEND_PULSE};
   char *text = rr_pipeline_recipe_compile(&in);
   assert(text && strstr(text, "pulsesrc  name=processor-mic"));
   assert(!strstr(text, "device=default"));
   assert(strstr(text, "processor-sink"));
   assert(strstr(text, "rate=16000,channels=1"));
   g_free(text);

   /* Native-rate mono capture must not be silently reduced to 16 kHz by
    * GStreamer; the compiled graph owns all downstream conversion. */
   in.endpoint = RR_PIPELINE_CAPTURE_NATIVE_MONO;
   in.pcm_rate_hz = 48000;
   text = rr_pipeline_recipe_compile(&in);
   assert(text && strstr(text, "rate=48000,channels=1"));
   assert(!strstr(text, "rate=16000,channels=1"));
   g_free(text);
   in.pcm_rate_hz = 16000;
   assert(!rr_pipeline_recipe_compile(&in));
   in.pcm_rate_hz = 48000;
   in.device_rate_hz = 44100;
   assert(!rr_pipeline_recipe_compile(&in));

   rr_pipeline_recipe_t out = {.endpoint = RR_PIPELINE_PLAYBACK_STEREO,
                               .device_rate_hz = 44100,
                               .pcm_rate_hz = 44100,
                               .channels = 2,
                               .device = "USB Audio DAC",
                               .backend = RR_PIPELINE_BACKEND_PULSE};
   text = rr_pipeline_recipe_compile(&out);
   assert(text && strstr(text, "appsrc name=processor-src"));
   assert(strstr(text, "rate=44100,channels=2"));
   assert(strstr(text, "device=\"USB Audio DAC\""));
   assert(strstr(text, "processor-vol"));
   g_free(text);

   out.device = "default";
   text = rr_pipeline_recipe_compile(&out);
   assert(text && strstr(text, "pulsesink  name=processor-speaker"));
   assert(!strstr(text, "device=default"));
   g_free(text);
   out.device = "x\" ! fakesink name=unsafe";
   text = rr_pipeline_recipe_compile(&out);
   assert(text && strstr(text, "device=\"x\\\" ! fakesink name=unsafe\""));
   g_free(text);

   out.device_rate_hz = 96000;
   assert(!rr_pipeline_recipe_compile(&out));
   out.device_rate_hz = 44100;
   out.pcm_rate_hz = 48000;
   assert(!rr_pipeline_recipe_compile(&out));
   out.pcm_rate_hz = 44100;
   out.device = "foo\nbar";
   assert(!rr_pipeline_recipe_compile(&out));
   rr_pipeline_recipe_t mac = {
      .endpoint = RR_PIPELINE_CAPTURE_MONO, .backend = RR_PIPELINE_BACKEND_COREAUDIO, .device = "default", .device_rate_hz = 48000, .pcm_rate_hz = 16000};
   text = rr_pipeline_recipe_compile(&mac);
   assert(text && strstr(text, "osxaudiosrc  name=processor-mic"));
   g_free(text);
   mac.endpoint = RR_PIPELINE_PLAYBACK_STEREO;
   mac.pcm_rate_hz = 48000;
   mac.device = "1234";
   text = rr_pipeline_recipe_compile(&mac);
   assert(text && strstr(text, "osxaudiosink device=1234"));
   g_free(text);
   mac.device = "USB DAC";
   assert(!rr_pipeline_recipe_compile(&mac));
   mac.device = "1 ! fakesink";
   assert(!rr_pipeline_recipe_compile(&mac));
   mac.device = "2147483648";
   assert(!rr_pipeline_recipe_compile(&mac));
   /* The graph compiler is independent of GTK and GStreamer runtime.
    * Node identity and user-controlled parameters cannot inject launch
    * syntax; malformed or ambiguous links are rejected before execution. */
   const rr_pipeline_property_t props[] = {
      {"volume", "0.75"}, {"name", "illegal"}
   };
   const rr_pipeline_graph_element_t elements[] = {
      {.id="source", .factory="appsrc", .output_rate_hz=48000},
      {.id="gain", .factory="volume", .properties=props, .property_count=1,
       .input_rate_hz=48000, .output_rate_hz=48000},
      {.id="sink", .factory="appsink", .input_rate_hz=48000}
   };
   const rr_pipeline_graph_edge_t edges[] = {{0,1},{1,2}};
   rr_pipeline_graph_recipe_t graph = {
      .elements=elements, .element_count=3, .edges=edges, .edge_count=2
   };
   char error[160];
   text = rr_pipeline_graph_recipe_compile(&graph, error, sizeof(error));
   assert(text && !*error);
   assert(!strcmp(text,
      "appsrc name=source ! volume name=gain volume=\\\"0.75\\\" ! appsink name=sink"));
   g_free(text);
   /* The array order does not determine the pipeline's execution order. */
   const rr_pipeline_graph_edge_t reordered[] = {{1,2},{0,1}};
   graph.edges = reordered;
   text = rr_pipeline_graph_recipe_compile(&graph, error, sizeof(error));
   assert(text && strstr(text, "appsrc name=source ! volume"));
   g_free(text);
   graph.edges = edges;
   const rr_pipeline_graph_edge_t cyclic[] = {{0,1},{1,0}};
   graph.edges = cyclic;
   assert(!rr_pipeline_graph_recipe_compile(&graph, error, sizeof(error)));
   assert(*error);
   graph.edges = edges;
   const rr_pipeline_graph_element_t mismatched[] = {
      {.id="source", .factory="appsrc", .output_rate_hz=48000},
      {.id="gain", .factory="volume", .input_rate_hz=16000, .output_rate_hz=16000},
      {.id="sink", .factory="appsink", .input_rate_hz=16000}
   };
   graph.elements = mismatched;
   assert(!rr_pipeline_graph_recipe_compile(&graph, error, sizeof(error)));
   graph.elements = elements;
   rr_pipeline_graph_element_t unsafe[3];
   memcpy(unsafe, elements, sizeof(unsafe));
   unsafe[1].id = "gain ! fakesink";
   graph.elements = unsafe;
   assert(!rr_pipeline_graph_recipe_compile(&graph, error, sizeof(error)));
   unsafe[1] = elements[1];
   unsafe[1].properties = props;
   unsafe[1].property_count = 2; /* name is reserved */
   assert(!rr_pipeline_graph_recipe_compile(&graph, error, sizeof(error)));

   g_print("pipeline recipes: PASS\n");

   return 0;
}
