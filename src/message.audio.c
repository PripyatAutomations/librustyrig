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
static bool profile_lane_valid(const rr_remote_audio_profile_t *p,
                               bool hq) {
   if(!rr_remote_audio_profile_valid(p))return false;
   if(p->codec==RR_REMOTE_AUDIO_OFF)return true;
   if(hq) {
      if(p->rate_hz!=44100u && p->rate_hz!=48000u)return false;
      return p->codec==RR_REMOTE_AUDIO_PCM_HQ ||
             p->codec==RR_REMOTE_AUDIO_OPUS;
   }
   return p->rate_hz==16000u && p->channels==1u &&
          p->codec!=RR_REMOTE_AUDIO_PCM_HQ;
}
bool rr_remote_audio_config_valid(const rr_remote_audio_config_t *c) {
   return c && profile_lane_valid(&c->lq,false) &&
          profile_lane_valid(&c->hq,true);
}
static bool profile_format(const rr_remote_audio_profile_t *p,
                           char *out,size_t capacity) {
   if(!out || !capacity || !rr_remote_audio_profile_valid(p))return false;
   int n=g_snprintf(out,capacity,"%s,%u,%u",
      rr_remote_audio_codec_name(p->codec),p->rate_hz,p->channels);
   return n>0 && (size_t)n<capacity;
}
static bool profile_parse(const char *wire,rr_remote_audio_profile_t *out) {
   return rr_remote_audio_profile_parse_offer(wire,out);
}
bool rr_remote_audio_config_from_trunk(const rr_audio_route_addon_t *addon,
                                       rr_remote_audio_config_t *config) {
   if(!addon || !config ||
      strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN) ||
      !memchr(addon->state,0,sizeof(addon->state)))return false;
   const char *first=strchr(addon->state,'|');
   const char *second=first?strchr(first+1,'|'):NULL;
   if(!first)return false;
   if(!second) {
      *config=(rr_remote_audio_config_t){0};
      return true;
   }
   const char *value=second+1;
   if(!*value || !strcmp(value,"secure")) {
      *config=(rr_remote_audio_config_t){0};
      return true;
   }
   const char *secure=strchr(value,'|');
   if(secure && strcmp(secure+1,"secure"))return false;
   const size_t n=secure?(size_t)(secure-value):strlen(value);
   if(n>=128u)return false;
   char field[128];
   memcpy(field,value,n);field[n]=0;
   rr_remote_audio_config_t parsed={0};
   if(!strncmp(field,"audio-v2=",9)) {
      const char *lq=field+9;
      const char *sep=strstr(lq,";hq:");
      if(!sep || strncmp(lq,"lq:",3))return false;
      char lq_text[64],hq_text[64];
      const size_t ln=(size_t)(sep-(lq+3));
      if(!ln || ln>=sizeof(lq_text) || !sep[4])return false;
      memcpy(lq_text,lq+3,ln);lq_text[ln]=0;
      g_strlcpy(hq_text,sep+4,sizeof(hq_text));
      if(!profile_parse(lq_text,&parsed.lq) ||
         !profile_parse(hq_text,&parsed.hq) ||
         !rr_remote_audio_config_valid(&parsed))return false;
   } else if(!strncmp(field,"audio=",6)) {
      rr_remote_audio_profile_t legacy={0};
      if(!profile_parse(field+6,&legacy))return false;
      if(legacy.codec==RR_REMOTE_AUDIO_OFF) {
         parsed.lq=legacy;
      } else if(legacy.rate_hz==16000u) parsed.lq=legacy;
      else if(legacy.rate_hz==44100u || legacy.rate_hz==48000u)
         parsed.hq=legacy;
      else return false;
      if(!rr_remote_audio_config_valid(&parsed))return false;
   } else return false;
   *config=parsed;
   return true;
}
bool rr_remote_audio_config_set_trunk(rr_audio_route_addon_t *addon,
                                      const rr_remote_audio_config_t *config) {
   if(!addon || !rr_remote_audio_config_valid(config) ||
      strcmp(addon->plugin_id,RR_AUDIO_ROUTE_MESSAGE_TRUNK_PAIR_PLUGIN) ||
      !memchr(addon->state,0,sizeof(addon->state)))return false;
   const char *first=strchr(addon->state,'|');
   const char *second=first?strchr(first+1,'|'):NULL;
   if(!first)return false;
   const char *tail=second?second+1:"";
   const size_t prefix=second?(size_t)(second-addon->state):
                               strlen(addon->state);
   const char *secure=strchr(tail,'|');
   if(secure && strcmp(secure+1,"secure"))return false;
   if(*tail && !secure && strcmp(tail,"secure") &&
      strncmp(tail,"audio=",6) && strncmp(tail,"audio-v2=",9))
      return false;
   if(*tail && !strcmp(tail,"secure"))secure=tail;
   char lq[64],hq[64];
   if(!profile_format(&config->lq,lq,sizeof(lq)) ||
      !profile_format(&config->hq,hq,sizeof(hq)))return false;
   char value[sizeof(addon->state)];
   int n=g_snprintf(value,sizeof(value),"%.*s|audio-v2=lq:%s;hq:%s%s",
      (int)prefix,addon->state,lq,hq,secure?"|secure":"");
   if(n<0 || (size_t)n>=sizeof(value))return false;
   g_strlcpy(addon->state,value,sizeof(addon->state));
   return true;
}
bool rr_remote_audio_profile_from_trunk(const rr_audio_route_addon_t *addon,
                                         rr_remote_audio_profile_t *profile) {
   rr_remote_audio_config_t config={0};
   if(!profile || !rr_remote_audio_config_from_trunk(addon,&config))return false;
   const bool has_lq=config.lq.codec!=RR_REMOTE_AUDIO_OFF;
   const bool has_hq=config.hq.codec!=RR_REMOTE_AUDIO_OFF;
   if(has_lq && has_hq)return false; /* Caller must select a lane. */
   *profile=has_lq?config.lq:config.hq;
   return true;
}
bool rr_remote_audio_profile_set_trunk(
                  rr_audio_route_addon_t *addon,
                  const rr_remote_audio_profile_t *profile) {
   if(!profile || !rr_remote_audio_profile_valid(profile))return false;
   rr_remote_audio_config_t config={0};
   if(profile->codec==RR_REMOTE_AUDIO_OFF) {
      config.lq=*profile;
   } else if(profile->rate_hz==16000u) config.lq=*profile;
   else if(profile->rate_hz==44100u || profile->rate_hz==48000u)
      config.hq=*profile;
   else return false;
   return rr_remote_audio_config_set_trunk(addon,&config);
}
static bool directions_valid(uint8_t directions) {
   return (directions & ~(RR_REMOTE_AUDIO_DIR_TX|RR_REMOTE_AUDIO_DIR_RX))==0;
}
bool rr_remote_audio_offer_encode(const rr_remote_audio_offer_t *offer,
                                  char *out,size_t capacity) {
   if(!offer || !out || !capacity ||
      !rr_remote_audio_config_valid(&offer->config) ||
      !directions_valid(offer->lq_directions) ||
      !directions_valid(offer->hq_directions) ||
      (offer->config.lq.codec==RR_REMOTE_AUDIO_OFF && offer->lq_directions) ||
      (offer->config.hq.codec==RR_REMOTE_AUDIO_OFF && offer->hq_directions))
      return false;
   char lq[64],hq[64];
   if(!profile_format(&offer->config.lq,lq,sizeof(lq)) ||
      !profile_format(&offer->config.hq,hq,sizeof(hq)))return false;
   int n=g_snprintf(out,capacity,"v2;lq=%s,%u;hq=%s,%u",
      lq,offer->lq_directions,hq,offer->hq_directions);
   return n>0 && (size_t)n<capacity;
}
bool rr_remote_audio_offer_parse(const char *wire,
                                 rr_remote_audio_offer_t *offer) {
   if(!wire || !offer || strlen(wire)>192u || strncmp(wire,"v2;lq=",6))
      return false;
   const char *sep=strstr(wire+6,";hq=");
   if(!sep)return false;
   char lq[80],hq[80];
   size_t ln=(size_t)(sep-(wire+6));
   if(!ln || ln>=sizeof(lq) || !sep[4] ||
      strlen(sep+4)>=sizeof(hq))return false;
   memcpy(lq,wire+6,ln);lq[ln]=0;
   g_strlcpy(hq,sep+4,sizeof(hq));
   char *lq_comma=strrchr(lq,',');
   char *hq_comma=strrchr(hq,',');
   if(!lq_comma || !hq_comma || !lq_comma[1] || !hq_comma[1])
      return false;
   for(const char *p=lq_comma+1;*p;p++)if(!g_ascii_isdigit(*p))return false;
   for(const char *p=hq_comma+1;*p;p++)if(!g_ascii_isdigit(*p))return false;
   rr_remote_audio_offer_t parsed={0};
   const guint64 lq_dir=g_ascii_strtoull(lq_comma+1,NULL,10);
   const guint64 hq_dir=g_ascii_strtoull(hq_comma+1,NULL,10);
   if(lq_dir>(RR_REMOTE_AUDIO_DIR_TX|RR_REMOTE_AUDIO_DIR_RX) ||
      hq_dir>(RR_REMOTE_AUDIO_DIR_TX|RR_REMOTE_AUDIO_DIR_RX))return false;
   parsed.lq_directions=(uint8_t)lq_dir;
   parsed.hq_directions=(uint8_t)hq_dir;
   *lq_comma=0;*hq_comma=0;
   if(!profile_parse(lq,&parsed.config.lq) ||
      !profile_parse(hq,&parsed.config.hq) ||
      !rr_remote_audio_config_valid(&parsed.config) ||
      !directions_valid(parsed.lq_directions) ||
      !directions_valid(parsed.hq_directions) ||
      (parsed.config.lq.codec==RR_REMOTE_AUDIO_OFF && parsed.lq_directions) ||
      (parsed.config.hq.codec==RR_REMOTE_AUDIO_OFF && parsed.hq_directions))
      return false;
   char canonical[256];
   if(!rr_remote_audio_offer_encode(&parsed,canonical,sizeof(canonical)) ||
      strcmp(canonical,wire))return false;
   *offer=parsed;
   return true;
}
bool rr_remote_audio_offers_compatible(const rr_remote_audio_offer_t *local,
                                       const rr_remote_audio_offer_t *remote) {
   if(!local || !remote ||
      !rr_remote_audio_config_valid(&local->config) ||
      !rr_remote_audio_config_valid(&remote->config) ||
      !directions_valid(local->lq_directions) ||
      !directions_valid(remote->lq_directions) ||
      !directions_valid(local->hq_directions) ||
      !directions_valid(remote->hq_directions))return false;
   const rr_remote_audio_profile_t *lp[]={&local->config.lq,&local->config.hq};
   const rr_remote_audio_profile_t *rp[]={&remote->config.lq,&remote->config.hq};
   const uint8_t ld[]={local->lq_directions,local->hq_directions};
   const uint8_t rd[]={remote->lq_directions,remote->hq_directions};
   for(unsigned i=0;i<2;i++) {
      if(lp[i]->codec==RR_REMOTE_AUDIO_OFF ||
         rp[i]->codec==RR_REMOTE_AUDIO_OFF) {
         if(lp[i]->codec!=rp[i]->codec || ld[i] || rd[i])return false;
         continue;
      }
      if(!rr_remote_audio_profiles_compatible(lp[i],rp[i]))return false;
      if((ld[i]&RR_REMOTE_AUDIO_DIR_TX) &&
         !(rd[i]&RR_REMOTE_AUDIO_DIR_RX))return false;
      if((ld[i]&RR_REMOTE_AUDIO_DIR_RX) &&
         !(rd[i]&RR_REMOTE_AUDIO_DIR_TX))return false;
      if((rd[i]&RR_REMOTE_AUDIO_DIR_TX) &&
         !(ld[i]&RR_REMOTE_AUDIO_DIR_RX))return false;
      if((rd[i]&RR_REMOTE_AUDIO_DIR_RX) &&
         !(ld[i]&RR_REMOTE_AUDIO_DIR_TX))return false;
   }
   return true;
}
