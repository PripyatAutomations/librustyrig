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
   p=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_PCM_LQ,16000,1};
   assert(rr_remote_audio_profile_set_trunk(&addon,&p));
   assert(rr_audio_route_message_trunk_config(&addon,&binding,NULL));
   assert(!strcmp(binding.endpoint,"station"));
   assert(rr_remote_audio_profile_from_trunk(&addon,&loaded));
   assert(loaded.codec==RR_REMOTE_AUDIO_PCM_LQ);
   assert(rr_remote_audio_pcm_kbps(&loaded)==256);
   p=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_PCM_HQ,48000,2};
   assert(rr_remote_audio_profile_set_trunk(&addon,&p));
   assert(rr_remote_audio_pcm_kbps(&p)==1536);
   p.rate_hz=44100;
   assert(rr_remote_audio_pcm_kbps(&p)==1411); /* truncation at kbps */
   p=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_OPUS,48000,1};
   assert(rr_remote_audio_profile_set_trunk(&addon,&p));
   assert(rr_remote_audio_pcm_kbps(&p)==0);
   assert(rr_remote_audio_profile_from_trunk(&addon,&loaded));
   assert(loaded.codec==RR_REMOTE_AUDIO_OPUS && loaded.rate_hz==48000);
   p=(rr_remote_audio_profile_t){RR_REMOTE_AUDIO_G722,48000,2};
   assert(!rr_remote_audio_profile_valid(&p));
   assert(!rr_remote_audio_profile_set_trunk(&addon,&p));
   strcpy(addon.state,"12345678-1234-4234-9234-123456789abc|station|audio=garbage,16,1");
   assert(!rr_audio_route_message_trunk_config(&addon,&binding,NULL));
   assert(!rr_remote_audio_profile_from_trunk(&addon,&loaded));
   return 0;
}
