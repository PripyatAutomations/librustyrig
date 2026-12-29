/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/message.route.h>
#include <glib.h>
#include <string.h>
#include <stdio.h>
static const char *const names[]={
   "off","opus","g722","flac","pcm-lq","pcm-hq"
};
const char *rr_remote_audio_codec_name(rr_remote_audio_codec_t codec) {
   return (unsigned)codec<G_N_ELEMENTS(names)?names[codec]:NULL;
}
bool rr_remote_audio_profile_valid(const rr_remote_audio_profile_t *p) {
   if(!p || !rr_remote_audio_codec_name(p->codec))return false;
   switch(p->codec) {
      case RR_REMOTE_AUDIO_OFF:
         return p->rate_hz==0 && p->channels==0;
      case RR_REMOTE_AUDIO_PCM_LQ:
      case RR_REMOTE_AUDIO_G722:
      case RR_REMOTE_AUDIO_FLAC:
         /* Bundled G.722/FLAC fwdsp pipelines are 16 kHz mono.
          * Never claim a stereo/HQ codec session the presets cannot run. */
         return p->rate_hz==16000 && p->channels==1;
      case RR_REMOTE_AUDIO_PCM_HQ:
         return (p->rate_hz==44100 || p->rate_hz==48000) &&
                (p->channels==1 || p->channels==2);
      case RR_REMOTE_AUDIO_OPUS:
         /* Opus LQ and 48k HQ mono/stereo presets exist today. */
         return (p->rate_hz==16000 && p->channels==1) ||
                (p->rate_hz==48000 && (p->channels==1 || p->channels==2));
   }
   return false;
}
unsigned rr_remote_audio_pcm_kbps(const rr_remote_audio_profile_t *p) {
   if(!rr_remote_audio_profile_valid(p) ||
      (p->codec!=RR_REMOTE_AUDIO_PCM_LQ &&
       p->codec!=RR_REMOTE_AUDIO_PCM_HQ))return 0;
   return p->rate_hz*p->channels*16u/1000u;
}
const char *rr_remote_audio_fwdsp_codec_id(
                 const rr_remote_audio_profile_t *p) {
   if(!rr_remote_audio_profile_valid(p))return NULL;
   switch(p->codec) {
      case RR_REMOTE_AUDIO_OPUS:
         return p->rate_hz==16000?"opus":
                p->channels==2?"ops2":"op48";
      case RR_REMOTE_AUDIO_G722: return "g722";
      case RR_REMOTE_AUDIO_FLAC: return "flac";
      default: return NULL; /* PCM stream bypasses codec worker. */
   }
}
bool rr_remote_audio_profiles_compatible(
           const rr_remote_audio_profile_t *a,
           const rr_remote_audio_profile_t *b) {
   return rr_remote_audio_profile_valid(a) &&
          rr_remote_audio_profile_valid(b) &&
          a->codec==b->codec && a->rate_hz==b->rate_hz &&
          a->channels==b->channels;
}
bool rr_remote_audio_profile_offer(const rr_remote_audio_profile_t *p,
                                   char *out,size_t capacity) {
   if(!out || capacity<16u || !rr_remote_audio_profile_valid(p))return false;
   int n=g_snprintf(out,capacity,"%s,%u,%u",
         rr_remote_audio_codec_name(p->codec),p->rate_hz,p->channels);
   return n>0 && (size_t)n<capacity;
}
bool rr_remote_audio_profile_parse_offer(const char *wire,
                                         rr_remote_audio_profile_t *out) {
   if(!wire || !out || strlen(wire)>48u)return false;
   const char *first=strchr(wire,',');
   if(!first || first==wire || !strchr(first+1,','))return false;
   const char *second=strchr(first+1,',');
   if(strchr(second+1,','))return false;
   rr_remote_audio_profile_t profile={0};
   bool found=false;
   size_t len=(size_t)(first-wire);
   for(unsigned i=0;i<G_N_ELEMENTS(names);i++)
      if(strlen(names[i])==len && !strncmp(names[i],wire,len)) {
         profile.codec=(rr_remote_audio_codec_t)i;
         found=true;
         break;
      }
   if(!found)return false;
   for(const char *q=first+1;q<second;q++)
      if(!g_ascii_isdigit(*q))return false;
   if(second==first+1 || !second[1])return false;
   for(const char *q=second+1;*q;q++)
      if(!g_ascii_isdigit(*q))return false;
   profile.rate_hz=(unsigned)g_ascii_strtoull(first+1,NULL,10);
   profile.channels=(unsigned)g_ascii_strtoull(second+1,NULL,10);
   if(!rr_remote_audio_profile_valid(&profile))return false;
   char canonical[64];
   if(!rr_remote_audio_profile_offer(&profile,canonical,sizeof(canonical)) ||
      strcmp(canonical,wire))return false;
   *out=profile;
   return true;
}
bool rr_remote_audio_profile_from_trunk(const rr_audio_route_addon_t *addon,
                                         rr_remote_audio_profile_t *profile) {
   if(!addon || !profile ||
      strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN) ||
      !memchr(addon->state,0,sizeof(addon->state)))return false;
   const char *a=strchr(addon->state,'|');
   if(!a)return false;
   const char *b=strchr(a+1,'|');
   rr_remote_audio_profile_t parsed={0};
   if(b && strcmp(b+1,"secure")) {
      if(strncmp(b+1,"audio=",6))return false;
      const char *end=strchr(b+1,'|');
      if(end && strcmp(end+1,"secure"))return false;
      size_t n=end?(size_t)(end-(b+7)):strlen(b+7);
      if(n>=64u)return false;
      char offer[64];
      memcpy(offer,b+7,n);
      offer[n]=0;
      /* Parse only the audio offer, not the independently validated
       * optional trailing secure marker. */
      if(!rr_remote_audio_profile_parse_offer(offer,&parsed))return false;
   }
   if(!rr_remote_audio_profile_valid(&parsed))return false;
   *profile=parsed;
   return true;
}
bool rr_remote_audio_profile_set_trunk(
                  rr_audio_route_addon_t *addon,
                  const rr_remote_audio_profile_t *profile) {
   if(!addon || !rr_remote_audio_profile_valid(profile) ||
      strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN) ||
      !memchr(addon->state,0,sizeof(addon->state)))return false;
   const char *first=strchr(addon->state,'|');
   if(!first)return false;
   const char *second=strchr(first+1,'|');
   size_t base=second?(size_t)(second-addon->state):strlen(addon->state);
   if(base>=sizeof(addon->state))return false;
   char value[sizeof(addon->state)];
   const bool secure=(second && !strcmp(second+1,"secure")) ||
      (second && g_str_has_suffix(second,"|secure"));
   int n=g_snprintf(value,sizeof(value),"%.*s|audio=%s,%u,%u%s",
       (int)base,addon->state,rr_remote_audio_codec_name(profile->codec),
       profile->rate_hz,profile->channels,secure?"|secure":"");
   if(n<0 || (size_t)n>=sizeof(value))return false;
   g_strlcpy(addon->state,value,sizeof(addon->state));
   return true;
}
