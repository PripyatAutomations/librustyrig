// SPDX-License-Identifier: GPL-2.0-only
/* Initial native provider for the four inline utility DSP families.
 * This file is a candidate module, NOT yet installed into a running graph.
 * Graph ownership and quiescent hot replacement belong to the host. */
#include <librustyrig/block.plugin.h>
#include <librustyrig/audio.processors.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>

#if defined(_WIN32)
#define RR_PLUGIN_EXPORT __declspec(dllexport)
#else
#define RR_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif
typedef struct {
   char kind; /* F Beep Buster, V speech, S squelch, C comfort noise */
   uint32_t rate;
   float threshold, level_db, reduction_db, sensitivity, score;
   bool bypass;
   rr_audio_inline_gate_t gate;
   rr_speech_detector_t vad;
   rr_audio_autonotch_t notch;
} rr_utility_plugin_t;

static const rr_block_plugin_port_v1_t gate_ports[]={
   {"input.pcm",RR_BLOCK_PLUGIN_PCM_F32,false,1},
   {"output.pcm",RR_BLOCK_PLUGIN_PCM_F32,true,1},
   {"control.level",RR_BLOCK_PLUGIN_NUMBER,false,1}
};
static const rr_block_plugin_port_v1_t speech_ports[]={
   {"input.pcm",RR_BLOCK_PLUGIN_PCM_F32,false,1},
   {"output.pcm",RR_BLOCK_PLUGIN_PCM_F32,true,1},
   {"output.score",RR_BLOCK_PLUGIN_NUMBER,true,1},
   {"output.cos",RR_BLOCK_PLUGIN_BOOLEAN,true,1}
};
static const rr_block_plugin_port_v1_t notch_ports[]={
   {"input.pcm",RR_BLOCK_PLUGIN_PCM_F32,false,1},
   {"output.pcm",RR_BLOCK_PLUGIN_PCM_F32,true,1},
   {"control.reduction_db",RR_BLOCK_PLUGIN_NUMBER,false,1},
   {"control.sensitivity",RR_BLOCK_PLUGIN_NUMBER,false,1},
   {"output.detect",RR_BLOCK_PLUGIN_BOOLEAN,true,1}
};
static const rr_block_plugin_class_v1_t classes[]={
   {"rr-core:dsp/beep-buster","Beep Buster",notch_ports,5,16000,48000},
   {"rr-core:dsp/speech-detector","Speech Detector",speech_ports,4,16000,48000},
   {"rr-core:audio/squelch","Squelch",gate_ports,3,16000,48000},
   {"rr-core:audio/cng","Comfort Noise Generator",gate_ports,3,16000,48000}
};

static void *utility_create(const char *type, const rr_block_plugin_instance_v1_t *cfg) {
   if(!type || !cfg || cfg->channels!=1 ||
      (cfg->rate!=16000 && cfg->rate!=44100 && cfg->rate!=48000))
      return NULL;
   char kind=0;
   if(!strcmp(type,classes[0].type_id))kind='F';
   else if(!strcmp(type,classes[1].type_id))kind='V';
   else if(!strcmp(type,classes[2].type_id))kind='S';
   else if(!strcmp(type,classes[3].type_id))kind='C';
   if(!kind)return NULL;
   rr_utility_plugin_t *u=calloc(1,sizeof(*u));
   if(!u)return NULL;
   u->kind=kind;
   u->rate=cfg->rate;
   u->threshold=kind=='S'?.6f:.5f;
   u->level_db=-48.f;
   u->reduction_db=30.f;
   u->sensitivity=5.f;
   rr_audio_inline_gate_init(&u->gate,cfg->rate,1,0xBED00001u);
   rr_speech_detector_init(&u->vad,cfg->rate);
   if(!rr_audio_autonotch_init_rate(&u->notch,cfg->rate)) {
      free(u);
      return NULL;
   }
   if(kind=='S')rr_audio_squelch_set(&u->gate.gate,.6f,.4f);
   if(kind=='C') {
      u->gate.comfort_enabled=true;
      rr_audio_inline_gate_set_adaptive(&u->gate,false,15.f);
      rr_comfort_noise_set(&u->gate.noise,-48.f,80.f);
   }
   return u;
}
static bool utility_process(void *instance,const float *in,float *out,
                            size_t count,float control) {
   rr_utility_plugin_t *u=instance;
   if(!u || !in || !out || !count || count>RR_BLOCK_PLUGIN_MAX_PROCESS_FRAMES)
      return false;
   switch(u->kind) {
   case 'F':
      if(u->bypass || u->reduction_db<=0.f) {
         memcpy(out,in,count*sizeof(*out));
      } else {
         u->notch.sensitivity=u->sensitivity;
         rr_audio_autonotch_process(&u->notch,in,out,count,u->reduction_db);
      }
      return true;
   case 'V':
      u->score=rr_speech_detector_process(&u->vad,in,count);
      memcpy(out,in,count*sizeof(*out));
      return true;
   case 'S':
      rr_audio_inline_gate_process(&u->gate,in,out,count,control);
      return true;
   case 'C':
      rr_comfort_noise_set(&u->gate.noise,u->level_db,80.f);
      rr_audio_inline_gate_process(&u->gate,in,out,count,-1.f);
      return true;
   default:return false;
   }
}
static bool utility_set(void *instance,const char *name,double value) {
   rr_utility_plugin_t *u=instance;
   if(!u || !name || !isfinite(value))return false;
   if(!strcmp(name,"reduction_db") && u->kind=='F' && value>=0. && value<=120.)
      u->reduction_db=(float)value;
   else if(!strcmp(name,"sensitivity") && u->kind=='F' && value>=0. && value<=10.)
      u->sensitivity=(float)value;
   else if(!strcmp(name,"bypass") && u->kind=='F' && (value==0. || value==1.)) {
      const bool next=value!=0.;
      if(next && !u->bypass) {
         /* Preserve user settings but do not reacquire from stale PCM. */
         rr_audio_autonotch_t *n=&u->notch;
         for(unsigned i=0;i<RR_AUDIO_AUTONOTCH_TRACKS;i++)
            memset(&n->tracks[i],0,sizeof(n->tracks[i]));
         n->window_count=n->active_count=0;
         n->hold_frames=0;
         n->frequency_hz=n->candidate_hz=n->steady_hz=n->blend=0.f;
      }
      u->bypass=next;
   }
   else if(!strcmp(name,"cw_enabled") && u->kind=='F' && (value==0. || value==1.))
      u->notch.cw_enabled=value!=0.;
   else if(!strcmp(name,"carrier_enabled") && u->kind=='F' && (value==0. || value==1.))
      u->notch.carrier_enabled=value!=0.;
   else if(!strcmp(name,"cw_tail_ms") && u->kind=='F' && value>=100. && value<=30000.)
      u->notch.cw_tail_ms=u->notch.hold_ms=(float)value;
   else if(!strcmp(name,"carrier_tail_ms") && u->kind=='F' && value>=1000. && value<=120000.)
      u->notch.carrier_tail_ms=(float)value;
   else if(!strcmp(name,"cw_detect_ms") && u->kind=='F' && value>=40. && value<=2000.)
      u->notch.cw_detect_ms=(float)value;
   else if(!strcmp(name,"carrier_detect_ms") && u->kind=='F' && value>=100. && value<=10000.)
      u->notch.carrier_detect_ms=(float)value;
   else if(!strcmp(name,"max_cw") && u->kind=='F' && value>=0. && value<=4. && floor(value)==value)
      u->notch.max_cw=(unsigned)value;
   else if(!strcmp(name,"max_carriers") && u->kind=='F' && value>=0. && value<=2. && floor(value)==value)
      u->notch.max_carriers=(unsigned)value;
   else if(!strcmp(name,"threshold") && u->kind=='V' && value>=0. && value<=1.)
      u->threshold=(float)value;
   else if(!strcmp(name,"level_db") && u->kind=='C' && value>=-100. && value<=-18.)
      u->level_db=(float)value;
   else return false;
   return true;
}
static bool utility_get(const void *instance,const char *name,double *out) {
   const rr_utility_plugin_t *u=instance;
   if(!u || !name || !out)return false;
   if(!strcmp(name,"score") && u->kind=='V')*out=u->score;
   else if(!strcmp(name,"cos") && u->kind=='V')*out=u->score>=u->threshold;
   else if(!strcmp(name,"reduction_db") && u->kind=='F')*out=u->reduction_db;
   else if(!strcmp(name,"sensitivity") && u->kind=='F')*out=u->sensitivity;
   else if(!strcmp(name,"bypass") && u->kind=='F')*out=u->bypass;
   else if(u->kind=='F' && !strcmp(name,"notch_count"))*out=u->notch.active_count;
   else if(u->kind=='F' && !strcmp(name,"notch_hz"))*out=u->notch.frequency_hz;
   else if(u->kind=='F' && !strncmp(name,"track.",6)) {
      unsigned slot=0;
      char property[24],extra=0;
      if(sscanf(name+6,"%u.%23[a-z_] %c",&slot,property,&extra)!=2 ||
         slot>=RR_AUDIO_AUTONOTCH_TRACKS)return false;
      const rr_audio_notch_track_t *t=&u->notch.tracks[slot];
      if(!strcmp(property,"hz"))*out=t->hz;
      else if(!strcmp(property,"blend"))*out=t->blend;
      else if(!strcmp(property,"hold_frames"))*out=t->hold_frames;
      else if(!strcmp(property,"mode"))*out=t->mode;
      else if(!strcmp(property,"observed"))*out=t->observed;
      else return false;
   }
   else if(!strcmp(name,"threshold") && u->kind=='V')*out=u->threshold;
   else if(!strcmp(name,"level_db") && u->kind=='C')*out=u->level_db;
   else return false;
   return true;
}
static bool utility_save(const void *instance,rr_block_plugin_state_v1_t *state) {
   if(!instance || !state || !state->bytes ||
      state->capacity<sizeof(rr_utility_plugin_t) ||
      sizeof(rr_utility_plugin_t)>RR_BLOCK_PLUGIN_MAX_STATE_BYTES)return false;
   memcpy(state->bytes,instance,sizeof(rr_utility_plugin_t));
   state->format_version=1;
   state->length=sizeof(rr_utility_plugin_t);
   return true;
}
static bool utility_restore(void *instance,const rr_block_plugin_state_v1_t *state) {
   rr_utility_plugin_t *u=instance;
   if(!u || !state || !state->bytes || state->format_version!=1 ||
      state->length!=sizeof(*u))return false;
   const rr_utility_plugin_t *saved=(const void *)state->bytes;
   if(saved->kind!=u->kind || saved->rate!=u->rate)return false;
   memcpy(u,saved,sizeof(*u));
   return true;
}
static const rr_block_plugin_api_v1_t api={
   .abi_version=RR_BLOCK_PLUGIN_ABI_VERSION,
   .struct_size=sizeof(rr_block_plugin_api_v1_t),
   .provider_id="rr-core:utility-dsp",
   .provider_version="0.2.0",
   .classes=classes,.class_count=sizeof(classes)/sizeof(classes[0]),
   .create=utility_create,.process=utility_process,
   .set_number=utility_set,.get_number=utility_get,
   .save_state=utility_save,.load_state=utility_restore,
   .destroy=free
};
RR_PLUGIN_EXPORT const rr_block_plugin_api_v1_t *
rr_block_plugin_entry_v1(uint32_t version) {
   return version==RR_BLOCK_PLUGIN_ABI_VERSION?&api:NULL;
}
