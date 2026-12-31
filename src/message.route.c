/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/message.route.h>
#include <string.h>
#include <glib.h>
static bool kind(const rr_audio_route_addon_t *node,bool *output) {
   if(!node)return false;
   if(!strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_IN_PLUGIN)) {
      if(output)*output=true;
      return true;
   }
   if(!strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_OUT_PLUGIN)) {
      if(output)*output=false;
      return true;
   }
   if(!strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN)) {
      if(output)*output=true; /* Both lanes; the pin determines direction. */
      return true;
   }
   return false;
}
bool rr_audio_route_message_trunk_config(const rr_audio_route_addon_t *node,
                                         rr_message_trunk_t *out,bool *output) {
   bool source=false;
   if(!kind(node,&source) || !memchr(node->state,0,sizeof(node->state)) ||
      !memchr(node->id,0,sizeof(node->id)) || !*node->id)
      return false;
   const char *sep=strchr(node->state,'|');
   if(!sep || (size_t)(sep-node->state)!=36u)return false;
   const char *audio=strchr(sep+1,'|');
   const bool paired=!strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN);
   const char *extra=audio?audio+1:NULL;
   bool secure=false;
   if(extra && !strcmp(extra,"secure"))secure=true;
   else if(extra && paired &&
           (!strncmp(extra,"audio=",6) || !strncmp(extra,"audio-v2=",9))) {
      const char *end=strchr(extra,'|');
      if(end && strcmp(end+1,"secure"))return false;
      secure=end!=NULL;
   } else if(extra)return false;
   /* Only one terminal secure marker is permitted; never silently
    * interpret unrecognized trunk state as a working encrypted link. */
   char peer[37],endpoint[65];
   const size_t endpoint_length=audio?(size_t)(audio-sep-1):
                                    strlen(sep+1);
   if(!endpoint_length || endpoint_length>=sizeof(endpoint))return false;
   memcpy(peer,node->state,36);
   peer[36]=0;
   memcpy(endpoint,sep+1,endpoint_length);
   endpoint[endpoint_length]=0;
   rr_message_trunk_t binding={0};
   if(!rr_message_trunk_configure(&binding,node->id,peer,endpoint))
      return false;
   if(paired) {
      rr_remote_audio_config_t config={0};
      if(!rr_remote_audio_config_from_trunk(node,&config))
         return false;
   }
   binding.paired=paired;
   binding.secure=secure;
   if(out)*out=binding;
   if(output)*output=source;
   return true;
}
bool rr_audio_route_message_trunk_pin(const rr_audio_route_addon_t *node,
                                      const char *pin,bool output,
                                      uint32_t *signal,uint32_t *rate) {
   bool source=false;
   rr_message_trunk_t binding={0};
   if(!pin || !rr_audio_route_message_trunk_config(node,&binding,&source) ||
      (!binding.paired && output!=source) ||
      strcmp(pin,output?"MESSAGE OUT":"MESSAGE IN"))return false;
   if(signal)*signal=RR_AG_SIGNAL_MESSAGE;
   if(rate)*rate=0;
   return true;
}
bool rr_audio_route_remote_pcm_pin(const rr_audio_route_addon_t *node,
                                   const char *pin,bool output,
                                   uint32_t *signal,uint32_t *rate) {
   if(!node || !pin ||
      strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN))
      return false;
   rr_message_trunk_t trunk={0};
   rr_remote_audio_profile_t audio={0};
   if(!rr_audio_route_message_trunk_config(node,&trunk,NULL) ||
      !rr_remote_audio_profile_from_trunk(node,&audio) ||
      audio.codec==RR_REMOTE_AUDIO_OFF)return false;
   const char *expected_l=output?"PCM OUT L":"PCM IN L";
   const char *expected_r=output?"PCM OUT R":"PCM IN R";
   if(strcmp(pin,expected_l) &&
      (audio.channels<2u || strcmp(pin,expected_r)))return false;
   if(signal)*signal=3u; /* RR_SIGNAL_PCM; shared native IC wire type */
   if(rate)*rate=audio.rate_hz;
   return true;
}
bool rr_audio_route_remote_pcm_lane_pin(const rr_audio_route_addon_t *node,
                                        const char *pin,bool output,bool hq,
                                        uint32_t *signal,uint32_t *rate) {
   if(!node || !pin ||
      strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN))
      return false;
   rr_message_trunk_t trunk={0};
   rr_remote_audio_config_t config={0};
   if(!rr_audio_route_message_trunk_config(node,&trunk,NULL) ||
      !rr_remote_audio_config_from_trunk(node,&config))return false;
   const rr_remote_audio_profile_t *profile=hq?&config.hq:&config.lq;
   if(profile->codec==RR_REMOTE_AUDIO_OFF)return false;
   const char *expected=hq?
      (output?"HQ PCM OUT L":"HQ PCM IN L"):
      (output?"LQ PCM OUT":"LQ PCM IN");
   const char *expected_r=output?"HQ PCM OUT R":"HQ PCM IN R";
   bool matched=!strcmp(pin,expected);
   if(hq && profile->channels==2u && !strcmp(pin,expected_r))
      matched=true;
   /* Existing single-profile pin IDs migrate to the one lane selected by
    * their saved clock. They are deliberately ambiguous and therefore
    * rejected once both lanes are enabled. */
   if(!matched && !(config.lq.codec!=RR_REMOTE_AUDIO_OFF &&
                    config.hq.codec!=RR_REMOTE_AUDIO_OFF)) {
      rr_remote_audio_profile_t legacy={0};
      if(rr_remote_audio_profile_from_trunk(node,&legacy) &&
         legacy.codec==profile->codec && legacy.rate_hz==profile->rate_hz &&
         legacy.channels==profile->channels) {
         const char *old=output?"PCM OUT L":"PCM IN L";
         const char *old_r=output?"PCM OUT R":"PCM IN R";
         matched=!strcmp(pin,old) ||
            (profile->channels==2u && !strcmp(pin,old_r));
      }
   }
   if(!matched)return false;
   if(signal)*signal=3u;
   if(rate)*rate=profile->rate_hz;
   return true;
}
bool rr_audio_route_remote_pcm_lane_block_ready(
      const rr_audio_route_document_t *doc,const char *id,
      bool incoming,bool hq) {
   if(!doc || !id || doc->addon_count>RR_AUDIO_ROUTE_MAX_ADDONS ||
      doc->ic_link_count>RR_AUDIO_ROUTE_MAX_IC_LINKS)return false;
   const rr_audio_route_addon_t *trunk=addon(doc,id);
   if(!trunk || strcmp(trunk->plugin_id,
                      RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN))return false;
   for(unsigned i=0;i<doc->ic_link_count;i++) {
      const rr_audio_route_ic_link_t *link=&doc->ic_links[i];
      if(strcmp(incoming?link->source:link->target,id))continue;
      const char *pin=incoming?link->source_pin:link->target_pin;
      if(rr_audio_route_remote_pcm_lane_pin(trunk,pin,incoming,hq,NULL,NULL))
         return true;
   }
   return false;
}
bool rr_audio_route_message_local_pin(const rr_audio_route_addon_t *node,
                                      const char *pin,bool output,
                                      uint32_t *signal,uint32_t *rate) {
   if(!node || !pin || !memchr(node->state,0,sizeof(node->state)) ||
      *node->state)return false;
   bool source=!strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SOURCE_PLUGIN);
   bool sink=!strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SINK_PLUGIN);
   if((!source && !sink) || output!=source ||
      strcmp(pin,source?"MESSAGE OUT":"MESSAGE IN"))return false;
   if(signal)*signal=RR_AG_SIGNAL_MESSAGE;
   if(rate)*rate=0;
   return true;
}
bool rr_audio_route_rpc_pin(const rr_audio_route_addon_t *node,
   const char *pin,bool output,uint32_t *signal,uint32_t *rate) {
   if(!node || !pin || !memchr(node->state,0,sizeof(node->state)))
      return false;
   const bool client=!strcmp(node->plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN);
   const bool service=!strcmp(node->plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN);
   /* RPC Client state is an optional secure-by-default property; all RPC
    * Service blocks remain host-controlled and stateless. */
   if((client && *node->state && strcmp(node->state,"secure")) ||
      (service && *node->state))return false;
   if(!client && !service)return false;
   const char *expected=client?
      (output?"REQUEST OUT":"REPLY IN"):
      (output?"REPLY OUT":"REQUEST IN");
   if(strcmp(pin,expected))return false;
   if(signal)*signal=RR_AG_SIGNAL_MESSAGE;
   if(rate)*rate=0;
   return true;
}
static const rr_audio_route_addon_t *addon(const rr_audio_route_document_t *doc,
                                           const char *id) {
   for(unsigned i=0;i<doc->addon_count;i++)
      if(!strcmp(doc->addons[i].id,id))return &doc->addons[i];
   return NULL;
}
bool rr_audio_route_remote_pcm_block_ready(
      const rr_audio_route_document_t *doc,const char *id,bool incoming) {
   if(!doc || !id || doc->addon_count>RR_AUDIO_ROUTE_MAX_ADDONS ||
      doc->ic_link_count>RR_AUDIO_ROUTE_MAX_IC_LINKS)return false;
   const rr_audio_route_addon_t *trunk=addon(doc,id);
   if(!trunk || strcmp(trunk->plugin_id,
                      RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN))return false;
   for(unsigned i=0;i<doc->ic_link_count;i++) {
      const rr_audio_route_ic_link_t *link=&doc->ic_links[i];
      if(strcmp(incoming?link->source:link->target,id))continue;
      const char *pin=incoming?link->source_pin:link->target_pin;
      if(rr_audio_route_remote_pcm_pin(trunk,pin,incoming,NULL,NULL))
         return true;
   }
   return false;
}
bool rr_audio_route_message_rpc_block_ready(
   const rr_audio_route_document_t *doc,const char *id,bool incoming) {
   if(!doc || !id || doc->addon_count>RR_AUDIO_ROUTE_MAX_ADDONS ||
      doc->ic_link_count>RR_AUDIO_ROUTE_MAX_IC_LINKS)return false;
   const rr_audio_route_addon_t *trunk=addon(doc,id);
   rr_message_trunk_t binding={0};
   bool output=false;
   if(!rr_audio_route_message_trunk_config(trunk,&binding,&output) ||
      (!binding.paired && output!=incoming))return false;
   for(unsigned k=0;k<doc->ic_link_count;k++) {
      const rr_audio_route_ic_link_t *link=&doc->ic_links[k];
      const char *on_trunk=incoming?link->source:link->target;
      const char *peer_id=incoming?link->target:link->source;
      const char *trunk_pin=incoming?link->source_pin:link->target_pin;
      const char *rpc_pin=incoming?link->target_pin:link->source_pin;
      if(strcmp(on_trunk,id) ||
         strcmp(trunk_pin,incoming?"MESSAGE OUT":"MESSAGE IN"))continue;
      const rr_audio_route_addon_t *rpc=addon(doc,peer_id);
      if(rpc && rr_audio_route_rpc_pin(rpc,rpc_pin,!incoming,NULL,NULL))
         return true;
   }
   return false;
}
bool rr_audio_route_message_block_ready(const rr_audio_route_document_t *doc,
     const char *block_id,bool incoming) {
   if(!doc || !block_id ||
      doc->addon_count>RR_AUDIO_ROUTE_MAX_ADDONS ||
      doc->ic_link_count>RR_AUDIO_ROUTE_MAX_IC_LINKS)return false;
   const rr_audio_route_addon_t *trunk=addon(doc,block_id);
   rr_message_trunk_t binding={0};bool output=false;
   if(!rr_audio_route_message_trunk_config(trunk,&binding,&output) ||
      (!binding.paired && output!=incoming))return false;
   for(unsigned k=0;k<doc->ic_link_count;k++) {
      const rr_audio_route_ic_link_t *link=&doc->ic_links[k];
      const char *on_trunk=incoming?link->source:link->target;
      const char *other_id=incoming?link->target:link->source;
      if(strcmp(on_trunk,block_id) ||
         strcmp(incoming?link->source_pin:link->target_pin,
                incoming?"MESSAGE OUT":"MESSAGE IN") ||
         strcmp(incoming?link->target_pin:link->source_pin,
                incoming?"MESSAGE IN":"MESSAGE OUT"))
         continue;
      const rr_audio_route_addon_t *other=addon(doc,other_id);
      if(other && rr_audio_route_message_local_pin(other,
                 incoming?"MESSAGE IN":"MESSAGE OUT",!incoming,NULL,NULL))
         return true;
   }
   return false;
}
bool rr_audio_route_trunk_peer_ready(const rr_audio_route_document_t *doc,
              const char *peer,const char *endpoint,bool incoming) {
   if(!doc || !peer || !endpoint ||
      !g_uuid_string_is_valid(peer) ||
      doc->addon_count>RR_AUDIO_ROUTE_MAX_ADDONS)return false;
   for(unsigned i=0;i<doc->addon_count;i++) {
      const rr_audio_route_addon_t *node=&doc->addons[i];
      rr_message_trunk_t t={0};
      if(!rr_audio_route_message_trunk_config(node,&t,NULL) ||
         g_ascii_strcasecmp(t.remote_node,peer) ||
         strcmp(t.endpoint,endpoint))continue;
      if(rr_audio_route_message_block_ready(doc,node->id,incoming) ||
         rr_audio_route_remote_pcm_block_ready(doc,node->id,incoming))
         return true;
   }
   return false;
}
bool rr_audio_route_message_peer_ready(const rr_audio_route_document_t *doc,
      const char *peer,const char *endpoint,bool incoming) {
   if(!doc || !peer || !endpoint ||
      doc->addon_count>RR_AUDIO_ROUTE_MAX_ADDONS ||
      !g_uuid_string_is_valid(peer))return false;
   for(unsigned i=0;i<doc->addon_count;i++) {
      const rr_audio_route_addon_t *trunk=&doc->addons[i];
      rr_message_trunk_t binding={0};
      if(rr_audio_route_message_trunk_config(trunk,&binding,NULL) &&
         !g_ascii_strcasecmp(binding.remote_node,peer) &&
         !strcmp(binding.endpoint,endpoint) &&
         rr_audio_route_message_block_ready(doc,trunk->id,incoming))
         return true;
   }
   return false;
}
rr_audio_graph_t *rr_audio_route_document_message_graph(
                                      const rr_audio_route_document_t *doc) {
   if(!doc || doc->addon_count>RR_AUDIO_ROUTE_MAX_ADDONS ||
      doc->ic_link_count>RR_AUDIO_ROUTE_MAX_IC_LINKS)return NULL;
   rr_audio_graph_t *graph=rr_audio_graph_new();
   if(!graph)return NULL;
   for(unsigned i=0;i<doc->addon_count;i++) {
      const rr_audio_route_addon_t *node=&doc->addons[i];
      rr_message_trunk_t binding={0};
      bool output=false;
      if(kind(node,NULL)) {
         if(!rr_audio_route_message_trunk_config(node,&binding,&output) ||
            !rr_message_graph_add_block(graph,node->id,
               binding.paired?RR_MSG_REMOTE_TRUNK_PAIR:
               output?RR_MSG_REMOTE_TRUNK_IN:RR_MSG_REMOTE_TRUNK_OUT))
            goto fail;
      } else if(!strcmp(node->plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN) ||
                !strcmp(node->plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN)) {
         bool client=!strcmp(node->plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN);
         if(!rr_audio_route_rpc_pin(node,client?"REQUEST OUT":"REPLY OUT",
                 true,NULL,NULL) ||
            !rr_message_graph_add_block(graph,node->id,
                 client?RR_MSG_RPC_CLIENT:RR_MSG_RPC_SERVICE))
            goto fail;
      } else if(!strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SOURCE_PLUGIN) ||
                !strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SINK_PLUGIN)) {
         output=!strcmp(node->plugin_id,RR_AUDIO_ROUTE_MESSAGE_SOURCE_PLUGIN);
         if(!rr_audio_route_message_local_pin(node,
              output?"MESSAGE OUT":"MESSAGE IN",output,NULL,NULL) ||
            !rr_audio_graph_add_node(graph,node->id,
              output?RR_AG_SOURCE:RR_AG_SINK) ||
            !rr_audio_graph_port_register_named(graph,node->id,
              RR_MSG_PORT_MESSAGE,RR_AG_SIGNAL_MESSAGE,output,0,FALSE,
              output?"MESSAGE OUT":"MESSAGE IN"))
            goto fail;
      }
   }
   for(unsigned i=0;i<doc->ic_link_count;i++) {
      const rr_audio_route_ic_link_t *link=&doc->ic_links[i];
      const rr_audio_route_addon_t *a=addon(doc,link->source);
      const rr_audio_route_addon_t *b=addon(doc,link->target);
      if(!a || !b)continue;
      bool from=rr_audio_route_message_trunk_pin(a,link->source_pin,true,NULL,NULL) ||
                rr_audio_route_message_local_pin(a,link->source_pin,true,NULL,NULL) ||
                rr_audio_route_rpc_pin(a,link->source_pin,true,NULL,NULL);
      bool to=rr_audio_route_message_trunk_pin(b,link->target_pin,false,NULL,NULL) ||
              rr_audio_route_message_local_pin(b,link->target_pin,false,NULL,NULL) ||
              rr_audio_route_rpc_pin(b,link->target_pin,false,NULL,NULL);
      if(!from || !to)continue; /* non-MESSAGE IC paths are owned elsewhere */
      const rr_audio_route_addon_t *src=addon(doc,link->source);
      const guint32 from_pin=src &&
          !strcmp(src->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN)?
          RR_MSG_PORT_PAIR_OUT:
          src && (!strcmp(src->plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN) ||
                  !strcmp(src->plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN))?
             (!strcmp(link->source_pin,"REQUEST OUT")?
                RR_MSG_PORT_REQUEST:RR_MSG_PORT_REPLY):RR_MSG_PORT_MESSAGE;
      const guint32 to_pin=(!strcmp(b->plugin_id,RR_AUDIO_ROUTE_RPC_CLIENT_PLUGIN) ||
                           !strcmp(b->plugin_id,RR_AUDIO_ROUTE_RPC_SERVICE_PLUGIN))?
          (!strcmp(link->target_pin,"REQUEST IN")?
             RR_MSG_PORT_REQUEST:RR_MSG_PORT_REPLY):RR_MSG_PORT_MESSAGE;
      if(!rr_audio_graph_port_connect(graph,link->source,from_pin,
                                link->target,to_pin,NULL))
         goto fail;
   }
   return graph;
fail:
   rr_audio_graph_free(graph);
   return NULL;
}
