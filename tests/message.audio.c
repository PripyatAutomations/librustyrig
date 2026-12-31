/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/message.route.h>
#include <assert.h>
#include <string.h>
int main(void) {
   rr_audio_route_addon_t addon={
      .id="remote.pair",.plugin_id=RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN,
      .state="12345678-1234-4234-9234-123456789abc|station"
   };
   rr_remote_audio_profile_t p={0},loaded={0};
   rr_message_trunk_t binding={0};
   assert(rr_audio_route_message_trunk_config(&addon,&binding,NULL));
   assert(rr_remote_audio_profile_from_trunk(&addon,&loaded));
   assert(loaded.codec==RR_REMOTE_AUDIO_OFF);
   assert(!rr_audio_route_remote_pcm_pin(&addon,"PCM IN L",false,NULL,NULL));
   p=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_PCM_LQ,16000,1};
   assert(rr_remote_audio_profile_set_trunk(&addon,&p));
   assert(rr_audio_route_message_trunk_config(&addon,&binding,NULL));
   assert(!strcmp(binding.endpoint,"station"));
   assert(rr_remote_audio_profile_from_trunk(&addon,&loaded));
   assert(loaded.codec==RR_REMOTE_AUDIO_PCM_LQ);
   assert(rr_remote_audio_pcm_kbps(&loaded)==256);

   /* Existing single-profile records migrate deterministically by clock:
    * 16 kHz becomes LQ; 44.1/48 kHz becomes HQ. */
   rr_remote_audio_config_t lanes={0},loaded_lanes={0};
   assert(rr_remote_audio_config_from_trunk(&addon,&loaded_lanes));
   assert(loaded_lanes.lq.codec==RR_REMOTE_AUDIO_PCM_LQ);
   assert(loaded_lanes.hq.codec==RR_REMOTE_AUDIO_OFF);
   p=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_PCM_HQ,44100,2};
   assert(rr_remote_audio_profile_set_trunk(&addon,&p));
   assert(rr_remote_audio_config_from_trunk(&addon,&loaded_lanes));
   assert(loaded_lanes.lq.codec==RR_REMOTE_AUDIO_OFF);
   assert(loaded_lanes.hq.codec==RR_REMOTE_AUDIO_PCM_HQ);
   lanes.lq=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_OPUS,16000,1};
   lanes.hq=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_PCM_HQ,48000,2};
   assert(rr_remote_audio_config_valid(&lanes));
   assert(rr_remote_audio_config_set_trunk(&addon,&lanes));
   assert(strstr(addon.state,"|audio-v2=lq:opus,16000,1;hq:pcm-hq,48000,2"));
   assert(rr_remote_audio_config_from_trunk(&addon,&loaded_lanes));
   assert(loaded_lanes.lq.codec==RR_REMOTE_AUDIO_OPUS);
   assert(loaded_lanes.hq.codec==RR_REMOTE_AUDIO_PCM_HQ);
   assert(rr_audio_route_message_trunk_config(&addon,&binding,NULL));
   assert(!rr_remote_audio_profile_from_trunk(&addon,&loaded));
   rr_remote_audio_offer_t local_offer={
      .config=lanes,
      .lq_directions=RR_REMOTE_AUDIO_DIR_TX|RR_REMOTE_AUDIO_DIR_RX,
      .hq_directions=RR_REMOTE_AUDIO_DIR_TX
   },peer_offer={
      .config=lanes,
      .lq_directions=RR_REMOTE_AUDIO_DIR_TX|RR_REMOTE_AUDIO_DIR_RX,
      .hq_directions=RR_REMOTE_AUDIO_DIR_RX
   },parsed_offer={0};
   char dual_offer[256]={0};
   assert(rr_remote_audio_offer_encode(&local_offer,dual_offer,sizeof(dual_offer)));
   assert(rr_remote_audio_offer_parse(dual_offer,&parsed_offer));
   assert(rr_remote_audio_offers_compatible(&local_offer,&peer_offer));
   /* Never accept an unrelated direction or codec as an alternate
    * path. Each stream needs the reciprocal direction on the peer. */
   peer_offer.hq_directions=RR_REMOTE_AUDIO_DIR_TX;
   assert(!rr_remote_audio_offers_compatible(&local_offer,&peer_offer));
   peer_offer.hq_directions=RR_REMOTE_AUDIO_DIR_RX;
   peer_offer.config.hq.rate_hz=44100u;
   assert(!rr_remote_audio_offers_compatible(&local_offer,&peer_offer));
   peer_offer.config.hq.rate_hz=48000u;
   assert(rr_remote_audio_offers_compatible(&local_offer,&peer_offer));
   peer_offer.lq_directions=RR_REMOTE_AUDIO_DIR_TX;
   assert(!rr_remote_audio_offers_compatible(&local_offer,&peer_offer));
   peer_offer.lq_directions=RR_REMOTE_AUDIO_DIR_TX|RR_REMOTE_AUDIO_DIR_RX;
   assert(rr_remote_audio_offers_compatible(&local_offer,&peer_offer));
   assert(!rr_remote_audio_offer_parse("v2;lq=opus,16000,1,255;hq=off,0,0,0",
                                       &parsed_offer));
   rr_remote_audio_config_t invalid_lanes=lanes;
   invalid_lanes.lq=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_PCM_HQ,48000,2};
   assert(!rr_remote_audio_config_valid(&invalid_lanes));
   p=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_PCM_LQ,16000,1};
   assert(rr_remote_audio_profile_set_trunk(&addon,&p));
   invalid_lanes=lanes;
   invalid_lanes.hq=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_G722,16000,1};
   assert(!rr_remote_audio_config_valid(&invalid_lanes));
   uint32_t wire_type=0,wire_rate=0;
   assert(rr_audio_route_remote_pcm_pin(&addon,"PCM IN L",false,
                                       &wire_type,&wire_rate));
   assert(wire_type==3u && wire_rate==16000u);
   assert(rr_audio_route_remote_pcm_pin(&addon,"PCM OUT L",true,
                                       &wire_type,&wire_rate));
   assert(!rr_audio_route_remote_pcm_pin(&addon,"PCM IN R",false,NULL,NULL));
   assert(!rr_audio_route_remote_pcm_pin(&addon,"MESSAGE IN",false,NULL,NULL));

   p=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_PCM_HQ,48000,2};
   assert(rr_remote_audio_profile_set_trunk(&addon,&p));
   assert(rr_remote_audio_pcm_kbps(&p)==1536);
   assert(rr_audio_route_remote_pcm_pin(&addon,"PCM IN R",false,
                                       &wire_type,&wire_rate));
   assert(wire_rate==48000u);
   assert(rr_audio_route_remote_pcm_pin(&addon,"PCM OUT R",true,NULL,NULL));
   p.rate_hz=44100;
   assert(rr_remote_audio_pcm_kbps(&p)==1411); /* truncation at kbps */
   p=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_OPUS,48000,1};
   assert(rr_remote_audio_profile_set_trunk(&addon,&p));
   assert(rr_remote_audio_pcm_kbps(&p)==0);
   assert(rr_remote_audio_profile_from_trunk(&addon,&loaded));
   assert(loaded.codec==RR_REMOTE_AUDIO_OPUS && loaded.rate_hz==48000);
   rr_remote_audio_profile_t match={RR_REMOTE_AUDIO_OPUS,48000,1};
   assert(rr_remote_audio_profiles_compatible(&p,&match));
   assert(!strcmp(rr_remote_audio_fwdsp_codec_id(&p),"op48"));
   match.channels=2;
   assert(!rr_remote_audio_profiles_compatible(&p,&match));
   match=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_OPUS,48000,2};
   assert(!strcmp(rr_remote_audio_fwdsp_codec_id(&match),"ops2"));
   match=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_OPUS,16000,1};
   assert(!strcmp(rr_remote_audio_fwdsp_codec_id(&match),"opus"));
   match=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_G722,16000,1};
   assert(!strcmp(rr_remote_audio_fwdsp_codec_id(&match),"g722"));
   match=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_FLAC,16000,1};
   assert(!strcmp(rr_remote_audio_fwdsp_codec_id(&match),"flac"));
   char offer[64]={0};
   rr_remote_audio_profile_t parsed={0};
   assert(rr_remote_audio_profile_offer(&p,offer,sizeof(offer)));
   assert(!strcmp(offer,"opus,48000,1"));
   assert(rr_remote_audio_profile_parse_offer(offer,&parsed));
   assert(rr_remote_audio_profiles_compatible(&p,&parsed));
   assert(!rr_remote_audio_profile_parse_offer("opus,48000,2", &parsed) ||
          !rr_remote_audio_profiles_compatible(&p,&parsed));
   assert(!rr_remote_audio_profile_parse_offer("opus,48000,1junk",&parsed));
   assert(!rr_remote_audio_profile_parse_offer("opus,48000,1,0",&parsed));
   assert(!rr_remote_audio_profile_parse_offer("unknown,16000,1",&parsed));
   assert(!rr_remote_audio_profile_parse_offer("opus,44100,1",&parsed));
   assert(!rr_remote_audio_profile_parse_offer("opus,-1,1",&parsed));
   assert(!rr_remote_audio_profile_parse_offer("opus,48000,4294967296",&parsed));
   /* Saved profiles must obey the same canonical grammar as peer offers. */
   strcpy(addon.state,"12345678-1234-4234-9234-123456789abc|station|audio=opus,+48000,1");
   assert(!rr_remote_audio_profile_from_trunk(&addon,&loaded));
   strcpy(addon.state,"12345678-1234-4234-9234-123456789abc|station|audio=opus,048000,1");
   assert(!rr_remote_audio_profile_from_trunk(&addon,&loaded));
   strcpy(addon.state,"12345678-1234-4234-9234-123456789abc|station|audio=opus,48000,1 ");
   assert(!rr_remote_audio_profile_from_trunk(&addon,&loaded));
   strcpy(addon.state,"12345678-1234-4234-9234-123456789abc|station|audio=opus,48000,1");
   assert(rr_remote_audio_profile_from_trunk(&addon,&loaded));
   assert(loaded.codec==RR_REMOTE_AUDIO_OPUS && loaded.rate_hz==48000);
   assert(rr_remote_audio_config_from_trunk(&addon,&loaded_lanes));
   assert(loaded_lanes.lq.codec==RR_REMOTE_AUDIO_OFF);
   assert(loaded_lanes.hq.codec==RR_REMOTE_AUDIO_OPUS);
   match=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_PCM_HQ,44100,2};
   assert(rr_remote_audio_fwdsp_codec_id(&match)==NULL);
   match=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_OPUS,44100,2};
   assert(!rr_remote_audio_profile_valid(&match));
   p=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_G722,48000,2};
   assert(!rr_remote_audio_profile_valid(&p));
   assert(!rr_remote_audio_profile_set_trunk(&addon,&p));
   strcpy(addon.state,"12345678-1234-4234-9234-123456789abc|station|audio=garbage,16,1");
   assert(!rr_audio_route_message_trunk_config(&addon,&binding,NULL));
   assert(!rr_remote_audio_profile_from_trunk(&addon,&loaded));
   /* MESSAGE encryption belongs to the trunk, not its PCM codec. */
   strcpy(addon.state,"12345678-1234-4234-9234-123456789abc|station|secure");
   assert(rr_audio_route_message_trunk_config(&addon,&binding,NULL));
   assert(binding.secure);
   assert(rr_remote_audio_profile_from_trunk(&addon,&loaded));
   assert(loaded.codec==RR_REMOTE_AUDIO_OFF);
   p=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_OPUS,48000,1};
   assert(rr_remote_audio_profile_set_trunk(&addon,&p));
   assert(strstr(addon.state,"|audio-v2=lq:off,0,0;hq:opus,48000,1|secure"));
   assert(rr_audio_route_message_trunk_config(&addon,&binding,NULL));
   assert(binding.secure);
   assert(rr_remote_audio_profile_from_trunk(&addon,&loaded));
   assert(loaded.codec==RR_REMOTE_AUDIO_OPUS);
   strcpy(addon.state,"12345678-1234-4234-9234-123456789abc|station|audio=opus,48000,1|secure|secure");
   assert(!rr_audio_route_message_trunk_config(&addon,&binding,NULL));
   strcpy(addon.state,"12345678-1234-4234-9234-123456789abc|station|audio=opus,48000,1|unknown");
   assert(!rr_audio_route_message_trunk_config(&addon,&binding,NULL));
   rr_audio_route_addon_t message={
      .id="remote.out",.plugin_id=RR_AUDIO_ROUTE_MESSAGE_TRUNK_OUT_PLUGIN,
      .state="12345678-1234-4234-9234-123456789abc|station|secure"
   };
   assert(rr_audio_route_message_trunk_config(&message,&binding,NULL));
   assert(binding.secure);
   strcpy(message.state,"12345678-1234-4234-9234-123456789abc|station|audio=opus,48000,1");
   assert(!rr_audio_route_message_trunk_config(&message,&binding,NULL));
   return 0;
}
