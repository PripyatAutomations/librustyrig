// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/audio.route.model.h>
#include <librustyrig/compound.graph.h>
#include <librustyaxe/json.h>
#include <glib.h>
#include <assert.h>
#include <string.h>
/* Factory discovery uses fwdsp; returned borrowed fields are valid in callback. */
static bool gst_inventory_probe(const rr_audio_gst_factory_info_t *info,void *user) {
   unsigned *count=user;
   assert(info && info->factory && *info->factory);
   assert(info->klass && info->description && info->plugin);
   ++*count;
   return *count<3;
}
/* Verify real request-pad metadata without loading GStreamer here. */
static bool gst_tee_pad_probe(const rr_audio_gst_pad_info_t *info, void *user) {
   unsigned *bits = user;
   if (!strcmp(info->name_template, "sink") && !info->output && !info->request) {
      *bits |= 1;
   }
   if (!strcmp(info->name_template, "src_%u") && info->output && info->request) {
      *bits |= 2;
   }
   return true;
}

static void gst_pipeline_metadata_test(void) {
   GError *error = NULL;
   const char *launch = "fakesrc name=src ! tee name=t "
                        "t. ! queue name=q1 ! fakesink name=s1 "
                        "t. ! queue name=q2 ! fakesink name=s2";
   gchar *json = rr_audio_gst_pipeline_inspect(launch, &error);
   assert(json && !error);
   dict *parsed = json2dict(json);
   g_free(json);
   assert(parsed && dict_get_llong(parsed, "node_count", 0) == 6);
   assert(dict_get_llong(parsed, "link_count", 0) == 5);
   int tee = -1;
   for (int i = 0; i < 6; i++) {
      char key[64];
      g_snprintf(key, sizeof(key), "nodes[%d].factory", i);
      if (!strcmp(dict_get(parsed, key, ""), "tee")) {
         tee = i;
      }
   }
   assert(tee >= 0);
   const char *first = NULL, *second = NULL;
   for (int i = 0; i < 5; i++) {
      char key[64];
      g_snprintf(key, sizeof(key), "links[%d].src", i);
      if (dict_get_llong(parsed, key, -1) != tee) {
         continue;
      }
      g_snprintf(key, sizeof(key), "links[%d].src_pad", i);
      const char *pad = dict_get(parsed, key, "");
      assert(*pad && !strchr(pad, '%'));
      if (!first) {
         first = pad;
      } else {
         second = pad;
      }
   }
   assert(first && second && strcmp(first, second));
   dict_free(parsed);
   json = rr_audio_gst_pipeline_inspect("rr-invalid-factory ! fakesink", &error);
   assert(!json && error);
   g_clear_error(&error);
   json = rr_audio_gst_pipeline_inspect("fakesink name=only", &error);
   assert(json && !error);
   parsed = json2dict(json);
   g_free(json);
   assert(parsed && dict_get_llong(parsed, "node_count", 0) == 1);
   assert(dict_get_llong(parsed, "link_count", -1) == 0);
   dict_free(parsed);
}

/* A newly added rig comes with its complete internal network PCM chain,
 * but must not claim an RX/TX hardware device without an explicit choice. */
static void provisioned_rig_transport_test(void) {
   rr_audio_route_document_t *doc=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_t *decoded=g_new0(rr_audio_route_document_t,1);
   assert(doc && decoded);
   rr_audio_route_document_init(doc);
   const char *uuid="a83eb2b3-6952-4b71-98d6-6386e5fe4071";
   unsigned page=0;
   assert(rr_audio_route_document_provision_rig_on_page(doc,uuid,"rig0",1,&page));
   assert(page==1 && doc->rig_count==1);
   assert(doc->capture_edge_count==0 && doc->sink_edge_count==0);
   assert(doc->capture_count==0 && doc->sink_count==0);
   const rr_audio_route_rig_t *rig=&doc->rigs[0];
   assert(rig->rtp_enabled && rig->state.remote_rx && rig->state.tx_playback);
   assert(!rig->state.capture_to_rx && !rig->state.playback_to_device);
   assert(!rig->state.serial_rx && !rig->state.capture_monitor);
   assert(!rig->state.talkback_to_serial && rig->state.talkback_to_codec);
   for(unsigned i=0;i<RR_AUDIO_ROUTE_RIG_BLOCKS;i++) assert(rig->placed[i]);
   rr_audio_route_matrix_t matrix={0};
   assert(rr_audio_route_compile_matrix(&rig->state,&matrix));
   assert(rr_audio_route_matrix_connected(&matrix,RR_AUDIO_ROUTE_SOURCE_CAPTURE,
                                          RR_AUDIO_ROUTE_SINK_TRANSPORT));
   assert(rr_audio_route_matrix_connected(&matrix,RR_AUDIO_ROUTE_SOURCE_TRANSPORT,
                                          RR_AUDIO_ROUTE_SINK_PLAYBACK));
   assert(rr_audio_route_matrix_connected(&matrix,RR_AUDIO_ROUTE_SOURCE_TRANSPORT,
                                          RR_AUDIO_ROUTE_SINK_TRANSPORT));
   assert(!rr_audio_route_matrix_connected(&matrix,RR_AUDIO_ROUTE_SOURCE_CAPTURE,
                                           RR_AUDIO_ROUTE_SINK_PLAYBACK));
   char *snapshot=rr_audio_route_document_format(doc);
   assert(snapshot && rr_audio_route_document_parse(snapshot,decoded,NULL,0));
   assert(decoded->rig_count==1 && decoded->rigs[0].state.remote_rx &&
          decoded->rigs[0].state.tx_playback &&
          decoded->rigs[0].state.talkback_to_codec);
   assert(decoded->capture_edge_count==0 && decoded->sink_edge_count==0);
   assert(rr_audio_route_document_provision_rig_on_page(decoded,uuid,"rig0",1,NULL));
   assert(decoded->rig_count==1);
   /* Deleting rig0 must not turn its add-on face, page position or
    * UUID/alias-referenced IC cables into permanent ghost graph blocks. */
   rr_audio_route_addon_t *addon=&decoded->addons[decoded->addon_count++];
   g_strlcpy(addon->id,"rig0.ic.debug",sizeof(addon->id));
   g_strlcpy(addon->plugin_id,"test.debug",sizeof(addon->plugin_id));
   rr_audio_route_page_block_t *placement=
      &decoded->page_blocks[decoded->page_block_count++];
   g_strlcpy(placement->block_id,"rig0.ic.debug",
             sizeof(placement->block_id));
   placement->page_id=1;
   rr_audio_route_ic_link_t *a=&decoded->ic_links[decoded->ic_link_count++];
   g_strlcpy(a->source,"rig0.mix.rx.lq",sizeof(a->source));
   g_strlcpy(a->source_pin,"PCM_OUT",sizeof(a->source_pin));
   g_strlcpy(a->target,"rig0.ic.debug",sizeof(a->target));
   g_strlcpy(a->target_pin,"PCM_IN",sizeof(a->target_pin));
   rr_audio_route_ic_link_t *b=&decoded->ic_links[decoded->ic_link_count++];
   g_snprintf(b->source,sizeof(b->source),"%s.mix.tx.lq",uuid);
   g_strlcpy(b->source_pin,"PCM_OUT",sizeof(b->source_pin));
   g_strlcpy(b->target,"rig0.ic.debug",sizeof(b->target));
   g_strlcpy(b->target_pin,"PCM_IN",sizeof(b->target_pin));
   assert(rr_audio_route_document_remove_rig(decoded,uuid,"rig0"));
   assert(decoded->rig_count==0 && decoded->addon_count==0);
   assert(decoded->ic_link_count==0);
   for(unsigned i=0;i<decoded->page_block_count;i++)
      assert(g_ascii_strncasecmp(decoded->page_blocks[i].block_id,"rig0.",5));
   g_free(snapshot);
   g_free(decoded);
   g_free(doc);
}
static void generator_properties_test(void) {
   rr_audio_route_document_t *doc = g_new0(rr_audio_route_document_t, 1);
   rr_audio_route_document_t *decoded = g_new0(rr_audio_route_document_t, 1);
   rr_audio_route_document_init(doc);
   doc->capture_count = 2;
   doc->captures[0] = (rr_audio_route_capture_node_t){
      .name = "testgen:sweep:1", .sample_rate_hz = 16000, .channels = 1,
      .x = 10, .y = 20, .generator_configured = true,
      .generator_params = {.15, 300., 1900., 2800., 2.5}};
   doc->captures[1] = (rr_audio_route_capture_node_t){
      .name = "testgen:pink:1", .sample_rate_hz = 48000, .channels = 1,
      .x = 30, .y = 40};
   assert(rr_audio_route_page_move(doc, "soundcard:testgen:sweep:1", 1));
   assert(rr_audio_route_page_move(doc, "soundcard:testgen:pink:1", 1));
   char *snapshot = rr_audio_route_document_format(doc);
   assert(snapshot && rr_audio_route_document_parse(snapshot, decoded, NULL, 0));
   assert(decoded->capture_count == 2);
   assert(decoded->captures[0].generator_configured);
   assert(!memcmp(decoded->captures[0].generator_params,
                  doc->captures[0].generator_params,
                  sizeof(doc->captures[0].generator_params)));
   assert(!decoded->captures[1].generator_configured);
   /* An out-of-band frequency or generator settings on a real card must
    * fail validation, not silently be replaced by defaults. */
   doc->captures[0].generator_params[1] = 8000.;
   assert(!rr_audio_route_document_format(doc));
   doc->captures[0].generator_params[1] = 300.;
   doc->captures[0].generator_params[0] = 1.1;
   assert(!rr_audio_route_document_format(doc));
   doc->captures[0].generator_params[0] = .15;
   g_strlcpy(doc->captures[0].name, "alsa:default", sizeof(doc->captures[0].name));
   doc->captures[0].sample_rate_hz = 48000;
   assert(!rr_audio_route_document_format(doc));
   g_free(snapshot);
   g_free(doc);
   g_free(decoded);
}
static void trunk_common_snapshot_test(void) {
   rr_audio_route_document_t *doc=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_t *copy=g_new0(rr_audio_route_document_t,1);
   assert(doc && copy);
   rr_audio_route_document_init(doc);
   unsigned i=0;
   assert(rr_audio_route_trunk_add(doc,1,90.,80.,&i));
   assert(rr_audio_route_trunk_select(doc,i,1,0));
   assert(doc->trunks[i].switch_common_face==1u);
   g_strlcpy(doc->trunks[i].switch_common_node,"soundcard:alsa:default",
             sizeof(doc->trunks[i].switch_common_node));
   doc->trunks[i].switch_common_pin=2u;
   doc->trunks[i].switch_rate_hz=44100u;
   g_strlcpy(doc->trunks[i].switch_cv_source,"cv.generator",
             sizeof(doc->trunks[i].switch_cv_source));
   doc->trunks[i].switch_cv_pin=3u;
   doc->trunks[i].switch_cv_face=0u;
   char *saved=rr_audio_route_document_format(doc);
   assert(saved);
   char reason[256]={0};
   assert(rr_audio_route_document_parse(saved,copy,reason,sizeof(reason)));
   const rr_audio_route_trunk_t *t=&copy->trunks[i];
   assert(t->switch_mode==1u && t->switch_selected==0u);
   assert(t->switch_common_face==1u && t->switch_common_pin==2u);
   assert(!strcmp(t->switch_common_node,"soundcard:alsa:default"));
   assert(t->switch_cv_face==0u && t->switch_cv_pin==3u);
   assert(!strcmp(t->switch_cv_source,"cv.generator"));
   assert(t->switch_rate_hz==44100u);
   assert(rr_audio_route_trunk_select(copy,i,0,0));
   assert(!copy->trunks[i].switch_common_node[0]);
   assert(!copy->trunks[i].switch_cv_source[0]);
   assert(!copy->trunks[i].switch_rate_hz);
   g_free(saved);g_free(copy);g_free(doc);
}
static void trunk_switch_snapshot_test(void) {
   rr_audio_route_document_t *doc=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_t *restored=g_new0(rr_audio_route_document_t,1);
   assert(doc && restored);
   rr_audio_route_document_init(doc);
   unsigned index=0;
   assert(rr_audio_route_trunk_add(doc,1,120.,100.,&index));
   assert(index==0 && !doc->trunks[index].switch_mode);
   doc->trunks[index].circuits=3;
   for(unsigned i=0;i<3;i++) {
      doc->trunks[index].channel[i].type=3; /* PCM selector circuits */
      doc->trunks[index].channel[i].direction=1;
   }
   assert(rr_audio_route_trunk_select(doc,index,2,3));
   assert(!rr_audio_route_trunk_circuit_active(&doc->trunks[index],0));
   assert(!rr_audio_route_trunk_circuit_active(&doc->trunks[index],1));
   assert(rr_audio_route_trunk_circuit_active(&doc->trunks[index],2));
   char *saved=rr_audio_route_document_format(doc);
   assert(saved);
   char reason[256]={0};
   assert(rr_audio_route_document_parse(saved,restored,reason,sizeof(reason)));
   assert(restored->trunks[index].switch_mode==2);
   assert(restored->trunks[index].switch_selected==3);
   assert(rr_audio_route_trunk_circuit_active(&restored->trunks[index],2));
   assert(rr_audio_route_trunk_select(restored,index,2,0));
   for(unsigned i=0;i<3;i++)
      assert(!rr_audio_route_trunk_circuit_active(&restored->trunks[index],i));
   assert(rr_audio_route_trunk_select(restored,index,0,0));
   for(unsigned i=0;i<3;i++)
      assert(rr_audio_route_trunk_circuit_active(&restored->trunks[index],i));
   assert(!rr_audio_route_trunk_select(restored,index,1,4));
   assert(!rr_audio_route_trunk_select(restored,index,2,4));
   /* A real PCM route (RR_SIGNAL_PCM=3) passes only through the
    * selected circuit; unrelated cables and ordinary trunks pass. */
   for(unsigned k=0;k<3;k++) {
      rr_audio_route_trunk_circuit_t *c=&restored->trunks[index].channel[k];
      c->type=3u;
      g_snprintf(c->source,sizeof(c->source),"src.%u",k);
      strcpy(c->destination,"sink.pcm");
      c->source_pin=k;
      c->destination_pin=0u;
   }
   assert(rr_audio_route_trunk_select(restored,index,1,2));
   assert(!rr_audio_route_trunk_pcm_link_active(restored,"src.0",0,"sink.pcm",0));
   assert(rr_audio_route_trunk_pcm_link_active(restored,"src.1",1,"sink.pcm",0));
   assert(!rr_audio_route_trunk_pcm_link_active(restored,"src.2",2,"sink.pcm",0));
   assert(rr_audio_route_trunk_pcm_link_active(restored,"unrelated",0,"sink.pcm",0));
   assert(rr_audio_route_trunk_select(restored,index,1,0));
   assert(!rr_audio_route_trunk_pcm_link_active(restored,"src.1",1,"sink.pcm",0));
   assert(rr_audio_route_trunk_select(restored,index,0,0));
   assert(rr_audio_route_trunk_pcm_link_active(restored,"src.1",1,"sink.pcm",0));
   assert(rr_audio_route_trunk_select(restored,index,1,1));
   assert(rr_audio_route_trunk_circuit_active(&restored->trunks[index],0));
   assert(!rr_audio_route_trunk_circuit_active(&restored->trunks[index],1));
   assert(!rr_audio_route_trunk_circuit_active(&restored->trunks[index],2));
   assert(rr_audio_route_trunk_select(restored,index,1,0));
   assert(!rr_audio_route_trunk_circuit_active(&restored->trunks[index],0));
   assert(rr_audio_route_trunk_select_cv(restored,index,1.49));
   assert(restored->trunks[index].switch_selected==1u);
   assert(rr_audio_route_trunk_select_cv(restored,index,2.51));
   assert(restored->trunks[index].switch_selected==3u);
   assert(rr_audio_route_trunk_select_cv(restored,index,9.0));
   assert(restored->trunks[index].switch_selected==0u);
   assert(!rr_audio_route_trunk_select_cv(restored,index,-1.0));
   assert(!rr_audio_route_trunk_select_cv(restored,index,11.0));
   assert(!rr_audio_route_trunk_select(restored,index,3,1));
   assert(!rr_audio_route_trunk_select(restored,index,1,
                                       RR_AUDIO_ROUTE_TRUNK_MAX_CIRCUITS+1));
   g_free(saved);
   g_free(restored);
   g_free(doc);
}
static void tci_native_graph_cables_test(void) {
   const char *uuid="00000000-0000-4000-8000-000000000456";
   rr_audio_route_document_t *doc=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_t *saved=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_init(doc);
   assert(rr_audio_route_document_ensure(doc,uuid));
   assert(!rr_audio_route_document_tci_rx_channel(doc,uuid,0));
   rr_audio_route_ic_link_t rx={0},tx={0},iq={0};
   char error[256]={0};
   g_snprintf(rx.source,sizeof(rx.source),"tci.%s.rx",uuid);
   g_strlcpy(rx.source_pin,"RX L",sizeof(rx.source_pin));
   g_snprintf(rx.target,sizeof(rx.target),"%s.mix.rx.hq",uuid);
   g_strlcpy(rx.target_pin,"L IN",sizeof(rx.target_pin));
   assert(rr_audio_route_document_ic_link_put(doc,&rx,error,sizeof(error)));
   assert(rr_audio_route_document_tci_rx_channel(doc,uuid,0));
   assert(!rr_audio_route_document_tci_rx_channel(doc,uuid,1));
   g_snprintf(tx.source,sizeof(tx.source),"%s.mix.tx.hq",uuid);
   g_strlcpy(tx.source_pin,"R OUT",sizeof(tx.source_pin));
   g_snprintf(tx.target,sizeof(tx.target),"tci.%s.tx",uuid);
   g_strlcpy(tx.target_pin,"TX R",sizeof(tx.target_pin));
   assert(rr_audio_route_document_ic_link_put(doc,&tx,error,sizeof(error)));
   assert(rr_audio_route_document_tci_tx_channel(doc,uuid,1));
   assert(!rr_audio_route_document_tci_tx_channel(doc,uuid,0));
   g_snprintf(iq.source,sizeof(iq.source),"tci.%s.iq",uuid);
   g_strlcpy(iq.source_pin,"IQ OUT",sizeof(iq.source_pin));
   g_snprintf(iq.target,sizeof(iq.target),"tci.%s.waterfall",uuid);
   g_strlcpy(iq.target_pin,"IQ IN",sizeof(iq.target_pin));
   assert(rr_audio_route_document_ic_link_put(doc,&iq,error,sizeof(error)));
   assert(rr_audio_route_document_tci_waterfall(doc,uuid));
   assert(rr_audio_route_document_tci_iq_connected(doc,uuid));
   rr_audio_route_ic_link_t invalid=rx;
   g_strlcpy(invalid.source_pin,"RX Z",sizeof(invalid.source_pin));
   assert(!rr_audio_route_document_ic_link_put(doc,&invalid,error,sizeof(error)));
   assert(doc->ic_link_count==3);
   char *serialized=rr_audio_route_document_format(doc);
   assert(serialized);
   assert(rr_audio_route_document_parse(serialized,saved,error,sizeof(error)));
   assert(saved->ic_link_count==3);
   assert(rr_audio_route_document_tci_waterfall(saved,uuid));
   assert(rr_audio_route_document_tci_iq_connected(saved,uuid));
   assert(rr_audio_route_document_tci_rx_channel(saved,uuid,0));
   assert(rr_audio_route_document_tci_tx_channel(saved,uuid,1));
   assert(!rr_audio_route_document_tci_rx_channel(saved,uuid,1));
   assert(rr_audio_route_document_ic_link_remove(saved,&rx));
   assert(!rr_audio_route_document_tci_rx_channel(saved,uuid,0));
   assert(rr_audio_route_document_ic_link_remove(saved,&iq));
   assert(!rr_audio_route_document_tci_iq_connected(saved,uuid));
   g_free(serialized);g_free(saved);g_free(doc);
}
int main(void) {
   tci_native_graph_cables_test();
   provisioned_rig_transport_test();
   trunk_switch_snapshot_test();
   trunk_common_snapshot_test();
   generator_properties_test();
   /* Built-in typed codec pages use the same launch strings as headless
    * fwdsp. Definitions must stay named exactly as [pipelines] keys. */
   static const char *const keys[]={
      "pc16.rx","pc16.tx","opus.rx","opus.tx",
      "oggv.rx","oggv.tx","flac.rx","flac.tx"
   };
   assert(rr_audio_codec_default_count()==G_N_ELEMENTS(keys));
   for(size_t i=0;i<G_N_ELEMENTS(keys);i++) {
      rr_audio_codec_template_t entry={0};
      assert(rr_audio_codec_default_at(i,&entry));
      assert(!strcmp(entry.name,keys[i]));
      assert(entry.launch && strstr(entry.launch,"appsink name="));
      assert(strstr(entry.launch,i%2?"name=tx-src":"name=rx-src"));
      assert(strstr(entry.launch,"tee name="));
   }
   assert(!rr_audio_codec_default_at(G_N_ELEMENTS(keys),NULL));

   /* The server editor and live codec adapters must agree on the PCM
    * clock and independent L/R pins for every negotiated format. */
   rr_audio_route_port_descriptor_t port={0};
   assert(rr_audio_route_transport_pin_count(1)==1);
   assert(rr_audio_route_transport_pin_count(2)==2);
   assert(rr_audio_route_transport_pin_count(0)==0);
   assert(rr_audio_route_transport_port_format_at("rig.test.transport",false,
                                                  16000,1,0,&port));
   assert(!strcmp(port.pin_id,"L_IN") && port.rate_hz==16000 &&
          !port.output && port.signal==RR_AUDIO_ROUTE_PORT_PCM);
   assert(!rr_audio_route_transport_port_format_at("rig.test.transport",false,
                                                   16000,1,1,&port));
   assert(rr_audio_route_transport_port_format_at("rig.test.transport",false,
                                                  48000,2,0,&port));
   assert(!strcmp(port.pin_id,"L_IN") && port.rate_hz==48000);
   assert(rr_audio_route_transport_port_format_at("rig.test.transport",false,
                                                  48000,2,1,&port));
   assert(!strcmp(port.pin_id,"R_IN") && port.rate_hz==48000);
   assert(rr_audio_route_transport_port_format_at("rig.test.transport",true,
                                                  48000,2,0,&port));
   assert(!strcmp(port.pin_id,"L_OUT") && port.output);
   assert(rr_audio_route_transport_port_format_at("rig.test.transport",true,
                                                  48000,2,1,&port));
   assert(!strcmp(port.pin_id,"R_OUT") && port.output);
   assert(!rr_audio_route_transport_port_format_at("rig.test.transport",true,
                                                   32000,2,0,&port));
   assert(!rr_audio_route_transport_port_format_at("rig.test.transport",true,
                                                   48000,3,0,&port));
   if (!g_getenv("RR_FWDSP_CATALOG_PATH") &&
       g_file_test("./fwdsp-worker", G_FILE_TEST_IS_EXECUTABLE)) {
      gchar *worker = g_canonicalize_filename("./fwdsp-worker", NULL);
      g_setenv("RR_FWDSP_CATALOG_PATH", worker, TRUE);
      g_free(worker);
   }
   unsigned factories = 0;
   size_t scanned = rr_audio_gst_factory_foreach(gst_inventory_probe, &factories);
   assert(scanned == factories && factories > 0 && factories <= 3);
   unsigned pads = 0;
   assert(rr_audio_gst_pad_foreach("tee", gst_tee_pad_probe, &pads) >= 2);
   assert(pads == 3);
   gst_pipeline_metadata_test();
   gboolean pending = FALSE;
   gchar *cached = rr_audio_gst_pipeline_inspect_cached("fakesrc name=async_src ! fakesink name=async_sink", &pending);
   assert(pending || cached);
   gint64 deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
   while (pending && g_get_monotonic_time() < deadline) {
      g_usleep(20000);
      g_free(cached);
      cached = rr_audio_gst_pipeline_inspect_cached("fakesrc name=async_src ! fakesink name=async_sink", &pending);
   }
   assert(!pending && cached);
   g_free(cached);
   gchar *worker = g_strdup(g_getenv("RR_FWDSP_CATALOG_PATH"));
   g_setenv("RR_FWDSP_CATALOG_PATH", "/nonexistent/rustyrig/fwdsp", TRUE);
   GError *catalog_error = NULL;
   assert(!rr_audio_gst_catalog_snapshot(&catalog_error) && catalog_error);
   g_clear_error(&catalog_error);
   if (worker) {
      g_setenv("RR_FWDSP_CATALOG_PATH", worker, TRUE);
   } else {
      g_unsetenv("RR_FWDSP_CATALOG_PATH");
   }
   g_free(worker);
   rr_audio_route_document_t *doc=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_init(doc);
   assert(rr_audio_route_page_move(doc,"local.source",1));
   unsigned dedicated=0;
   assert(rr_audio_route_page_add(doc,"other","",&dedicated));
   assert(rr_audio_route_page_move(doc,"local.saved",dedicated));
   /* Domain metadata survives v7 snapshots. The execution authority for a
    * specialized page is not an ordinary routing/trunk block. */
   unsigned gst_page=0,gr_page=0,lv2_page=0;
   assert(rr_audio_route_page_add(doc,"GStreamer","",&gst_page));
   assert(rr_audio_route_page_add(doc,"GNU Radio","",&gr_page));
   assert(rr_audio_route_page_add(doc,"LV2","",&lv2_page));
   doc->pages[2].type=RR_AUDIO_PAGE_GSTREAMER;
   doc->pages[3].type=RR_AUDIO_PAGE_GNURADIO;
   doc->pages[4].type=RR_AUDIO_PAGE_LV2;
   assert(!rr_audio_route_page_move(doc,"local.source",gst_page));
   assert(!rr_audio_route_page_move(doc,"local.source",gr_page));
   assert(!rr_audio_route_page_move(doc,"local.source",lv2_page));
   unsigned invalid_pair=0;
   assert(!rr_audio_route_trunk_add(doc,gst_page,10.,10.,&invalid_pair));
   /* Publish once, insert twice: the serialized ICs must retain unique
    * instance identities while sharing the same versioned definition. */
   rr_compound_catalog_t *catalog=rr_compound_catalog_new();
   assert(catalog);
   rr_compound_graph_t *processor=rr_compound_graph_new();
   assert(processor);
   assert(rr_compound_graph_set_page_type(processor,RR_COMPOUND_PAGE_GSTREAMER));
   assert(rr_compound_graph_add_native(processor,"gain","volume","gst"));
   assert(rr_compound_graph_add_port(processor,"gain","sink",3,16000,false,false));
   assert(rr_compound_graph_add_port(processor,"gain","src",3,16000,true,false));
   assert(rr_compound_graph_expose(processor,catalog,"PCM_IN",false,"gain","sink"));
   assert(rr_compound_graph_expose(processor,catalog,"PCM_OUT",true,"gain","src"));
   char ic_error[256]={0};
   assert(rr_compound_catalog_publish(catalog,"user.fx.gain",1,processor,
      ic_error,sizeof(ic_error)));
   char *serialized_catalog=rr_compound_catalog_format(catalog);
   assert(serialized_catalog);
   assert(rr_audio_route_document_compounds_put(doc,serialized_catalog,
      ic_error,sizeof(ic_error)));
   char first_ic[96]={0},second_ic[96]={0};
   assert(rr_audio_route_compound_instance_add(doc,"user.fx.gain",1,
      100.,100.,first_ic,sizeof(first_ic),ic_error,sizeof(ic_error)));
   assert(rr_audio_route_compound_instance_add(doc,"user.fx.gain",1,
      400.,100.,second_ic,sizeof(second_ic),ic_error,sizeof(ic_error)));
   assert(strcmp(first_ic,second_ic));
   assert(doc->addon_count==2);
   /* Only one outside IC label changes; the shared definition and the
    * second placement retain their original identity. */
   assert(rr_audio_route_compound_instance_set_label(doc,first_ic,
      "My SSB Receiver"));
   assert(!rr_audio_route_compound_instance_set_label(doc,first_ic,
      "Invalid\\nLabel"));
   assert(!strcmp(doc->addons[0].label,"My SSB Receiver"));
   assert(!doc->addons[1].label[0]);
   char *labeled_snapshot=rr_audio_route_document_format(doc);
   rr_audio_route_document_t *label_read=g_new0(rr_audio_route_document_t,1);
   assert(labeled_snapshot && label_read &&
      rr_audio_route_document_parse(labeled_snapshot,label_read,
         ic_error,sizeof(ic_error)));
   assert(!strcmp(label_read->addons[0].label,"My SSB Receiver"));
   assert(!label_read->addons[1].label[0]);
   g_free(label_read);g_free(labeled_snapshot);
   rr_audio_route_ic_link_t in={0},between={0};
   const char *test_uuid="00000000-0000-4000-8000-000000000123";
   assert(rr_audio_route_document_ensure(doc,test_uuid));
   g_snprintf(in.source,sizeof(in.source),"%s.mix.rx.lq",test_uuid);
   g_strlcpy(in.source_pin,"PCM OUT",sizeof(in.source_pin));
   g_strlcpy(in.target,first_ic,sizeof(in.target));
   g_strlcpy(in.target_pin,"PCM_IN",sizeof(in.target_pin));
   if(!rr_audio_route_document_ic_link_put(doc,&in,ic_error,sizeof(ic_error))) {
      g_printerr("Native-to-IC fixture rejected: %s (source=%s target=%s)\n",
                 ic_error,in.source,in.target);
      abort();
   }
   assert(rr_audio_route_document_ic_link_put(doc,&in,ic_error,sizeof(ic_error)));
   assert(doc->ic_link_count==1); /* duplicate insertion is idempotent */
   g_strlcpy(between.source,first_ic,sizeof(between.source));
   g_strlcpy(between.source_pin,"PCM_OUT",sizeof(between.source_pin));
   g_strlcpy(between.target,second_ic,sizeof(between.target));
   g_strlcpy(between.target_pin,"PCM_IN",sizeof(between.target_pin));
   assert(rr_audio_route_document_ic_link_put(doc,&between,ic_error,sizeof(ic_error)));
   rr_audio_route_ic_link_t invalid=between;
   g_strlcpy(invalid.source_pin,"NOT_A_PIN",sizeof(invalid.source_pin));
   assert(!rr_audio_route_document_ic_link_put(doc,&invalid,ic_error,sizeof(ic_error)));
   invalid=in;
   g_strlcpy(invalid.source,"other.source",sizeof(invalid.source));
   assert(!rr_audio_route_document_ic_link_put(doc,&invalid,ic_error,sizeof(ic_error)));
   assert(doc->ic_link_count==2);
   assert(!strcmp(rr_audio_route_compound_instance_definition(&doc->addons[0]),
      "user.fx.gain"));
   assert(!rr_audio_route_compound_instance_add(doc,"user.fx.gain",gst_page,
      20.,20.,NULL,0,ic_error,sizeof(ic_error)));
   assert(!rr_audio_route_document_compounds_put(doc,"",ic_error,sizeof(ic_error)));
   rr_compound_catalog_text_free(serialized_catalog);
   rr_compound_catalog_free(catalog);
   char *typed=rr_audio_route_document_format(doc);
   assert(typed);
   rr_audio_route_document_t *typed_read=g_new0(rr_audio_route_document_t,1);
   char typed_reason[256]={0};
   assert(rr_audio_route_document_parse(typed,typed_read,typed_reason,sizeof(typed_reason)));
   assert(typed_read->pages[2].type==RR_AUDIO_PAGE_GSTREAMER);
   assert(typed_read->pages[3].type==RR_AUDIO_PAGE_GNURADIO);
   assert(typed_read->pages[4].type==RR_AUDIO_PAGE_LV2);
   assert(typed_read->addon_count==2);
   assert(typed_read->ic_link_count==2);
   assert(!strcmp(typed_read->ic_links[0].target,first_ic));
   assert(!strcmp(typed_read->ic_links[1].source,first_ic));
   assert(strcmp(typed_read->addons[0].id,typed_read->addons[1].id));
   assert(!strcmp(rr_audio_route_compound_instance_definition(
      &typed_read->addons[1]),"user.fx.gain"));
   assert(rr_audio_route_document_addon_remove(typed_read,first_ic));
   assert(typed_read->ic_link_count==0); /* delete retires inbound/outbound cables */
   g_free(typed_read);
   g_free(typed);

   unsigned old_pair=0;
   assert(rr_audio_route_trunk_add(doc,1,300.,200.,&old_pair));
   const char *blocks[]={"local.source","local.hidden"};
   char *baseline=rr_audio_route_document_format(doc);
   assert(baseline);
   unsigned child=0,pair=0;
   char reason[256]={0};
   assert(rr_audio_route_compound_page(doc,1,"Receive Mixer",
      blocks,G_N_ELEMENTS(blocks),120.,100.,&child,&pair,reason,sizeof(reason)));
   assert(child>1 && pair==old_pair+1);
   rr_audio_route_document_t *undone=g_new0(rr_audio_route_document_t,1);
   assert(rr_audio_route_document_parse(baseline,undone,reason,sizeof(reason)));
   assert(undone->trunk_count==old_pair+1);
   assert(undone->page_count==5);
   g_free(undone);
   g_free(baseline);
   assert(doc->trunks[pair].compound_page==child);
   assert(doc->trunks[pair].page[0]==1 && doc->trunks[pair].page[1]==child);
   assert(doc->trunks[old_pair].page[0]==child &&
          doc->trunks[old_pair].page[1]==child);
   assert(rr_audio_route_page_of(doc,"local.hidden")==child);
   assert(rr_audio_route_page_of(doc,"local.saved")==dedicated);
   assert(rr_audio_route_compound_shape_set(doc,pair,9));
   assert(!rr_audio_route_compound_shape_set(doc,pair,12));
   rr_audio_route_face_control_t ctl={.kind=0,.x=64.,.y=192.};
   g_strlcpy(ctl.id,"control.gain",sizeof(ctl.id));
   g_strlcpy(ctl.label,"Gain",sizeof(ctl.label));
   assert(rr_audio_route_compound_control_put(doc,pair,&ctl));
   ctl.y=204.;
   assert(rr_audio_route_compound_control_put(doc,pair,&ctl));
   assert(doc->trunks[pair].face_control_count==1);
   assert(!rr_audio_route_trunk_remove(doc,pair));
   char *saved=rr_audio_route_document_format(doc);
   assert(saved);
   rr_audio_route_document_t *read=g_new0(rr_audio_route_document_t,1);
   assert(rr_audio_route_document_parse(saved,read,reason,sizeof(reason)));
   assert(read->trunks[pair].compound_page==child);
   assert(read->trunks[pair].compound_shape==9);
   assert(read->trunks[pair].face_control_count==1);
   assert(!strcmp(read->trunks[pair].face_controls[0].id,"control.gain"));
   assert(read->trunks[pair].face_controls[0].y==204.);
   /* Broken parent/child metadata must be refused before APPLY. */
   read->trunks[pair].compound_page=dedicated;
   assert(!rr_audio_route_document_format(read));
   g_free(read);
   read=g_new0(rr_audio_route_document_t,1);
   assert(rr_audio_route_document_parse(saved,read,reason,sizeof(reason)));
   assert(rr_audio_route_compound_control_remove(read,pair,"control.gain"));
   assert(read->trunks[pair].face_control_count==0);
   unsigned grandchild=0,nested=0;
   assert(rr_audio_route_compound_page(read,child,"Filter",
      NULL,0,120.,100.,&grandchild,&nested,reason,sizeof(reason)));
   assert(read->trunks[pair].page[1]==child); /* enclosing B stays put */
   assert(read->trunks[nested].page[1]==grandchild);
   g_free(saved);g_free(read);g_free(doc);

   /* Saved v6 graphs must survive the upgrade. Both canonical 12-slot
    * layouts and older 14-slot layouts serialize back as version 7. */
   rr_audio_route_document_t *layout=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_init(layout);
   const char *uuid="a1234567-1234-1234-1234-123456789abc";
   rr_audio_route_rig_t *rig=rr_audio_route_document_ensure(layout,uuid);
   assert(rig);
   for (unsigned i=0;i<RR_AUDIO_ROUTE_RIG_BLOCKS;i++) {
      rig->placed[i]=true;rig->x[i]=100.+i*10.;rig->y[i]=200.+i*10.;
   }
   char *v7=rr_audio_route_document_format(layout);
   assert(v7);
   rr_audio_route_document_t *converted=g_new0(rr_audio_route_document_t,1);
   assert(rr_audio_route_document_parse(v7,converted,reason,sizeof(reason)));
   for (unsigned i=0;i<RR_AUDIO_ROUTE_RIG_BLOCKS;i++) {
      assert(converted->rigs[0].placed[i]);
      assert(converted->rigs[0].x[i]==100.+i*10.);
      assert(converted->rigs[0].y[i]==200.+i*10.);
   }
   char *roundtrip=rr_audio_route_document_format(converted);
   assert(roundtrip);
   GKeyFile *serialized=g_key_file_new();
   assert(g_key_file_load_from_data(serialized,roundtrip,-1,G_KEY_FILE_NONE,NULL));
   assert(g_key_file_get_integer(serialized,"audio-routing","version",NULL)==7);
   GKeyFile *legacy=g_key_file_new();
   assert(g_key_file_load_from_data(legacy,v7,-1,G_KEY_FILE_NONE,NULL));
   g_key_file_set_integer(legacy,"audio-routing","version",6);
   gchar *old_text=g_key_file_to_data(legacy,NULL,NULL);
   rr_audio_route_document_t *rejected=g_new0(rr_audio_route_document_t,1);
   assert(rr_audio_route_document_parse(old_text,converted,reason,sizeof(reason)));
   for (unsigned i=0; i<RR_AUDIO_ROUTE_RIG_BLOCKS; i++) {
      assert(converted->rigs[0].placed[i]);
      assert(converted->rigs[0].x[i]==100.+i*10.);
      assert(converted->rigs[0].y[i]==200.+i*10.);
   }
   char *upgraded=rr_audio_route_document_format(converted);
   assert(upgraded);
   assert(g_key_file_load_from_data(serialized,upgraded,-1,G_KEY_FILE_NONE,NULL));
   assert(g_key_file_get_integer(serialized,"audio-routing","version",NULL)==7);
   g_free(upgraded);

   /* Exercise actual old coordinates, including both retired slots.
    * Slot 0 stays put; old slots 2..12 map to new slots 1..11. */
   char group[80];
   g_snprintf(group,sizeof(group),"rig.%s",uuid);
   for (unsigned i=0; i<14; i++) {
      char xkey[16], ykey[16];
      g_snprintf(xkey,sizeof(xkey),"x%u",i);
      g_snprintf(ykey,sizeof(ykey),"y%u",i);
      g_key_file_set_double(legacy,group,xkey,1000.+i*10.);
      g_key_file_set_double(legacy,group,ykey,2000.+i*10.);
   }
   gchar *old_layout=g_key_file_to_data(legacy,NULL,NULL);
   assert(rr_audio_route_document_parse(old_layout,converted,reason,sizeof(reason)));
   for (unsigned i=0; i<RR_AUDIO_ROUTE_RIG_BLOCKS; i++) {
      const unsigned old_slot=i ? i+1 : 0;
      assert(converted->rigs[0].placed[i]);
      assert(converted->rigs[0].x[i]==1000.+old_slot*10.);
      assert(converted->rigs[0].y[i]==2000.+old_slot*10.);
   }
   assert(converted->capture_count==layout->capture_count);
   assert(converted->sink_count==layout->sink_count);
   assert(converted->capture_edge_count==layout->capture_edge_count);
   assert(converted->sink_edge_count==layout->sink_edge_count);
   upgraded=rr_audio_route_document_format(converted);
   assert(upgraded);
   assert(g_key_file_load_from_data(serialized,upgraded,-1,G_KEY_FILE_NONE,NULL));
   assert(g_key_file_get_integer(serialized,"audio-routing","version",NULL)==7);
   assert(!g_key_file_has_key(serialized,group,"x12",NULL));
   assert(!g_key_file_has_key(serialized,group,"x13",NULL));
   g_free(upgraded);
   g_free(old_layout);

   /* Unwrapping preserves the inside page and blocks, never deleting a
    * connected interface or an instance referencing its definition. */
   rr_audio_route_document_t *unwrap=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_init(unwrap);
   unsigned inside=0,wrapper=0;
   assert(rr_audio_route_compound_page(unwrap,1,"Reusable Routing",NULL,0,
                                      120,100,&inside,&wrapper,reason,sizeof(reason)));
   assert(rr_audio_route_page_valid(unwrap,inside));
   assert(rr_audio_route_compound_unwrap_page(unwrap,inside,reason,sizeof(reason)));
   assert(rr_audio_route_page_valid(unwrap,inside));
   assert(unwrap->trunk_count==0);
   assert(!rr_audio_route_compound_unwrap_page(unwrap,inside,reason,sizeof(reason)));
   g_free(unwrap);
   /* Reference inventory is explicit, even for an empty convertible IC. */
   rr_audio_route_document_t *inventory_doc=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_init(inventory_doc);
   unsigned inventory_page=0,inventory_trunk=0;
   assert(rr_audio_route_compound_page(inventory_doc,1,"Inventory",NULL,0,
      120,100,&inventory_page,&inventory_trunk,reason,sizeof(reason)));
   rr_audio_route_ic_references_t refs={0};
   char listed[512]={0};
   assert(rr_audio_route_compound_references(inventory_doc,inventory_page,
      &refs,listed,sizeof(listed)));
   assert(refs.instances==0 && refs.nested_definitions==0 &&
      refs.wires==0 && refs.interface_circuits==0);
   assert(!listed[0]);
   g_free(inventory_doc);
   /* A referenced definition can only unwrap through explicitly opted-in
    * instance removal, which also removes saved placement and external links. */
   rr_audio_route_document_t *cascade=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_init(cascade);
   unsigned cascade_page=0,cascade_pair=0;
   assert(rr_audio_route_compound_page(cascade,1,"Test IC",NULL,0,
      120,100,&cascade_page,&cascade_pair,reason,sizeof(reason)));
   rr_compound_catalog_t *cascade_catalog=rr_compound_catalog_new();
   rr_compound_graph_t *cascade_graph=rr_compound_graph_new();
   char cascade_id[96]={0},cascade_definition[96]={0};
   g_snprintf(cascade_definition,sizeof(cascade_definition),
      "page.%u",cascade_page);
   assert(rr_compound_catalog_publish(cascade_catalog,cascade_definition,1,
      cascade_graph,reason,sizeof(reason)));
   char *cascade_text=rr_compound_catalog_format(cascade_catalog);
   assert(cascade_text && rr_audio_route_document_compounds_put(
      cascade,cascade_text,reason,sizeof(reason)));
   assert(rr_audio_route_compound_instance_add(cascade,cascade_definition,1,
      300,200,cascade_id,sizeof(cascade_id),reason,sizeof(reason)));
   assert(!rr_audio_route_compound_unwrap_page(cascade,cascade_page,
      reason,sizeof(reason)));
   assert(cascade->trunk_count==1 && cascade->addon_count==1);
   assert(rr_audio_route_compound_unwrap_page_with_instances(cascade,
      cascade_page,true,reason,sizeof(reason)));
   assert(cascade->trunk_count==0 && cascade->addon_count==0);
   rr_compound_catalog_t *retired=rr_compound_catalog_parse(
      cascade->compound_catalog,reason,sizeof(reason));
   assert(retired && !rr_compound_catalog_graph(retired,cascade_definition));
   rr_compound_catalog_free(retired);
   assert(rr_audio_route_page_valid(cascade,cascade_page));
   rr_compound_catalog_text_free(cascade_text);
   rr_compound_catalog_free(cascade_catalog);
   g_free(cascade);
   /* Malformed legacy coordinates still fail validation. */
   assert(g_key_file_remove_key(legacy,group,"y2",NULL));
   gchar *broken_layout=g_key_file_to_data(legacy,NULL,NULL);
   assert(!rr_audio_route_document_parse(broken_layout,rejected,reason,sizeof(reason)));
   assert(strstr(reason,"legacy rig coordinates"));
   g_free(broken_layout);
   /* Unknown future schemas are not compatible either; reject instead of
    * misinterpreting new pin/compound fields as older graph metadata. */
   g_key_file_set_integer(legacy,"audio-routing","version",8);
   gchar *future_text=g_key_file_to_data(legacy,NULL,NULL);
   assert(!rr_audio_route_document_parse(future_text,rejected,reason,sizeof(reason)));
   assert(strstr(reason,"Unsupported PCM graph version 8"));
   assert(strstr(reason,"accepts versions 6 and 7"));
   g_free(future_text);
   /* A section-overflow error must report the actual limit, not the
    * misleading generic "header or syntax" message. */
   GString *oversized = g_string_new(v7);
   for (unsigned i = 0; i < 3500; ++i)
      g_string_append_printf(oversized, "[extra.%u]\nvalue=1\n", i);
   char overflow_error[256] = {0};
   rr_audio_route_document_t *overflow_doc = g_new0(rr_audio_route_document_t, 1);
   assert(!rr_audio_route_document_parse(oversized->str, overflow_doc,
                                          overflow_error, sizeof(overflow_error)));
   assert(strstr(overflow_error, "section capacity"));
   g_free(overflow_doc);
   g_string_free(oversized, TRUE);
   g_key_file_unref(serialized);g_key_file_unref(legacy);
   g_free(rejected);g_free(roundtrip);g_free(old_text);g_free(v7);
   g_free(converted);g_free(layout);
   return 0;
}
