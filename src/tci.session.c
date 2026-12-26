/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/tci.session.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
/* TCI sample-format values are names; retain the numeric form accepted
 * by some implementations without making GLib a codec dependency. */
static bool ascii_equal_fold(const char *a,const char *b) {
   if(!a || !b)return false;
   while(*a && *b) {
      if(tolower((unsigned char)*a)!=tolower((unsigned char)*b))
         return false;
      a++;b++;
   }
   return !*a && !*b;
}
static bool unsigned_arg(const char *s,uint64_t max,uint64_t *out) {
   if(!s || !*s || *s=='-' || *s=='+')return false;
   errno=0;char *end=NULL;
   unsigned long long value=strtoull(s,&end,10);
   if(errno || !end || *end || end==s || value>max)return false;
   *out=(uint64_t)value;return true;
}
static bool boolean_arg(const char *s,bool *value) {
   if(!strcmp(s,"true") || !strcmp(s,"1")) {*value=true;return true;}
   if(!strcmp(s,"false") || !strcmp(s,"0")) {*value=false;return true;}
   return false;
}
static bool receiver_arg(const rr_tci_command_t *cmd,unsigned *r) {
   uint64_t value=0;
   if(!unsigned_arg(cmd->args[0],7,&value))return false;
   *r=(unsigned)value;return true;
}
rr_tci_operation_t rr_tci_request_decode(const rr_tci_command_t *c,
                                         rr_tci_request_t *out) {
   if(!out)return RR_TCI_INVALID;
   /* Query/unknown/malformed commands must never leak a previous action,
    * especially a previous TRX=true, to callers examining the result. */
   memset(out,0,sizeof(*out));
   if(!c || !c->name[0] || c->argc>RR_TCI_MAX_ARGS)
      return RR_TCI_INVALID;
   rr_tci_request_t r={0};
   uint64_t n=0;
   const char *verb=c->name;
   if(!strcmp(verb,"vfo")) {
      if(c->argc==2 || c->argc==0)return RR_TCI_NOOP;
      if(c->argc!=3 || !receiver_arg(c,&r.receiver) ||
         !unsigned_arg(c->args[1],1,&n))return RR_TCI_INVALID;
      r.channel=(unsigned)n;
      if(!unsigned_arg(c->args[2],6000000000ULL,&r.frequency_hz))
         return RR_TCI_INVALID;
      if(!r.frequency_hz)return RR_TCI_INVALID;
      r.operation=RR_TCI_SET_VFO;
   } else if(!strcmp(verb,"modulation")) {
      if(c->argc==1)return RR_TCI_NOOP;
      if(c->argc!=2 || !receiver_arg(c,&r.receiver) ||
         !c->args[1][0] || strlen(c->args[1])>=sizeof(r.modulation))
         return RR_TCI_INVALID;
      for(size_t i=0;c->args[1][i];i++) {
         unsigned char ch=(unsigned char)c->args[1][i];
         if(!((ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||
              (ch>='0'&&ch<='9')||ch=='-'))return RR_TCI_INVALID;
      }
      strcpy(r.modulation,c->args[1]);
      r.operation=RR_TCI_SET_MODE;
   } else if(!strcmp(verb,"dds")) {
      if(c->argc==1)return RR_TCI_NOOP;
      if(c->argc!=2 || !receiver_arg(c,&r.receiver) ||
         !unsigned_arg(c->args[1],6000000000ULL,&r.frequency_hz))
         return RR_TCI_INVALID;
      r.operation=RR_TCI_SET_DDS;
   } else if(!strcmp(verb,"trx")) {
      if(c->argc==1)return RR_TCI_NOOP;
      if((c->argc!=2 && c->argc!=3) ||
         !receiver_arg(c,&r.receiver) ||
         !boolean_arg(c->args[1],&r.transmit))
         return RR_TCI_INVALID;
      /* Explicit TCI source must be selected by the consumer before
       * audio transmission; the request itself never starts radio TX. */
      if(c->argc==3 && strcmp(c->args[2],"tci") &&
         strcmp(c->args[2],"micpc") &&
         strcmp(c->args[2],"mic1") &&
         strcmp(c->args[2],"mic2"))
         return RR_TCI_INVALID;
      r.operation=RR_TCI_REQUEST_TRX;
   } else if(!strcmp(verb,"audio_start") || !strcmp(verb,"audio_stop") ||
             !strcmp(verb,"iq_start") || !strcmp(verb,"iq_stop")) {
      if(c->argc!=1 || !receiver_arg(c,&r.receiver))return RR_TCI_INVALID;
      r.operation=!strcmp(verb,"audio_start")?RR_TCI_AUDIO_START:
         !strcmp(verb,"audio_stop")?RR_TCI_AUDIO_STOP:
         !strcmp(verb,"iq_start")?RR_TCI_IQ_START:RR_TCI_IQ_STOP;
   } else if(!strcmp(verb,"audio_stream_sample_type")) {
      if(c->argc==0)return RR_TCI_NOOP;
      if(c->argc!=1)return RR_TCI_INVALID;
      static const char *const names[]={
         "int16","int24","int32","float32"
      };
      bool recognized=false;
      for(unsigned i=0;i<4u;i++)
         if(ascii_equal_fold(c->args[0],names[i])) {
            r.value=i;recognized=true;break;
         }
      if(!recognized) {
         if(!unsigned_arg(c->args[0],3u,&n))
            return RR_TCI_INVALID;
         r.value=(unsigned)n;
      }
      r.operation=RR_TCI_AUDIO_FORMAT;
   } else if(!strcmp(verb,"audio_samplerate") ||
             !strcmp(verb,"iq_samplerate") ||
             !strcmp(verb,"audio_stream_channels")) {
      if(c->argc==0)return RR_TCI_NOOP;
      if(c->argc!=1 || !unsigned_arg(c->args[0],768000,&n))
         return RR_TCI_INVALID;
      r.value=(unsigned)n;
      if(!strcmp(verb,"audio_samplerate")) {
         if(n!=8000 && n!=12000 && n!=16000 && n!=24000 &&
            n!=44100 && n!=48000 && n!=96000)return RR_TCI_INVALID;
         r.operation=RR_TCI_AUDIO_RATE;
      } else if(!strcmp(verb,"iq_samplerate")) {
         if(n!=48000 && n!=96000 && n!=192000 && n!=384000)
            return RR_TCI_INVALID;
         r.operation=RR_TCI_IQ_RATE;
      } else {
         if(n!=1 && n!=2)return RR_TCI_INVALID;
         r.operation=RR_TCI_AUDIO_CHANNELS;
      }
   } else return RR_TCI_NOOP;
   *out=r;return r.operation;
}
