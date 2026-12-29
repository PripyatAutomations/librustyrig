// SPDX-License-Identifier: GPL-2.0-only
/* rrlv2dsp: one supervised native LV2 process per IC placement.
 * Explicit directed-acyclic mono DSP graph; no GStreamer, GTK, graph/rig or PTT access.
 * Shared fwdsp framed S16LE stdin/stdout and fd3 control/READY protocol.
 */
#define _POSIX_C_SOURCE 200809L
#include <lilv/lilv.h>
#include <lv2/atom/atom.h>
#include <lv2/atom/util.h>
#include <lv2/midi/midi.h>
#include <lv2/urid/urid.h>
#include <lv2/options/options.h>
#include <lv2/buf-size/buf-size.h>
#include <lv2/parameters/parameters.h>
#include <libfwdspmgr/fwdsp-child-protocol.h>
#include <libfwdspmgr/lv2-worker-limits.h>
#include <librustyscript/signal.gate.h>
#include <libfwdspmgr/lv2-midi-short.h>
#include <libfwdspmgr/lv2-aux-frame.h>
#include <glib.h>
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define LV2D_MAX_PORTS 256u
#define LV2D_MAX_FRAME 65536u
#define LV2D_BLOCK 1024u
#define LV2D_MIDI_BUFFER 2048u
#define LV2D_MIDI_PENDING 16u
typedef struct {
   char *symbol;
   float value,held_value,min,max;
   bool writable,has_min,has_max;
   bool cv_input,cv_output,control_input,control_output;
   bool aux_emitted;
   double aux_previous;
   gint64 aux_sent_us;
   float *cv_samples; /* LV2 CVPort is audio-rate, not a scalar ControlPort */
} lv2d_port_t;
typedef struct {
   char *id,*uri;
   LilvInstance *instance;
   lv2d_port_t ports[LV2D_MAX_PORTS];
   uint32_t port_count;
   int audio_in,audio_out;
   float input[LV2D_BLOCK],output[LV2D_BLOCK];
   bool activated;
   int midi_in,midi_out;
   char *midi_in_symbol,*midi_out_symbol;
   uint8_t *atom_input,*atom_output;
   uint8_t midi_bytes[LV2D_MIDI_PENDING][3];
   uint8_t midi_lengths[LV2D_MIDI_PENDING];
   unsigned midi_pending;
} lv2d_effect_t;

/* One stable URI map per worker; shared by all LV2 plugins in this process.
 * URID 0 is reserved/invalid. Mapping is performed by the control-owned
 * worker, not by the client's PCM callback. */
typedef struct {
   GHashTable *forward;
   GPtrArray *reverse;
} lv2d_urid_registry_t;
static LV2_URID lv2d_urid_map(LV2_URID_Map_Handle handle,const char *uri) {
   lv2d_urid_registry_t *r=handle;
   if(!r || !uri)return 0;
   gpointer found=g_hash_table_lookup(r->forward,uri);
   if(found)return (LV2_URID)GPOINTER_TO_UINT(found);
   LV2_URID id=(LV2_URID)r->reverse->len+1;
   g_ptr_array_add(r->reverse,g_strdup(uri));
   g_hash_table_insert(r->forward,g_strdup(uri),GUINT_TO_POINTER(id));
   return id;
}
static const char *lv2d_urid_unmap(LV2_URID_Unmap_Handle handle,LV2_URID id) {
   lv2d_urid_registry_t *r=handle;
   return r && id && id<=r->reverse->len?
      g_ptr_array_index(r->reverse,id-1):NULL;
}

static int read_full(int fd,void *buffer,size_t len) {
   uint8_t *p=buffer;
   while(len) {
      ssize_t n=read(fd,p,len);
      if(n==0)return 0;
      if(n<0){if(errno==EINTR)continue;return -1;}
      p+=n;len-=(size_t)n;
   }
   return 1;
}
static bool write_full(int fd,const void *data,size_t len) {
   const uint8_t *p=data;
   while(len) {
      ssize_t n=write(fd,p,len);
      if(n<0 && errno==EINTR)continue;
      if(n<=0)return false;
      p+=n;len-=(size_t)n;
   }
   return true;
}
static uint32_t frame_length(const uint8_t h[4]) {
   return ((uint32_t)h[0]<<24)|((uint32_t)h[1]<<16)|
          ((uint32_t)h[2]<<8)|(uint32_t)h[3];
}
static bool frame_write(const uint8_t *data,uint32_t bytes) {
   uint8_t h[4]={(uint8_t)(bytes>>24),(uint8_t)(bytes>>16),
                 (uint8_t)(bytes>>8),(uint8_t)bytes};
   return write_full(STDOUT_FILENO,h,4) &&
          write_full(STDOUT_FILENO,data,bytes);
}
/* Frame bit is scoped to native processor stdout; PCM stays separate. */
static bool aux_frame_write(const rr_lv2_aux_frame_t *event) {
   if(!rr_lv2_aux_valid(event))return false;
   const uint32_t frame=(uint32_t)sizeof(*event)|FWDSP_FRAME_STREAM_HEADER;
   uint8_t h[4]={(uint8_t)(frame>>24),(uint8_t)(frame>>16),
                 (uint8_t)(frame>>8),(uint8_t)frame};
   return write_full(STDOUT_FILENO,h,sizeof(h)) &&
          write_full(STDOUT_FILENO,event,sizeof(*event));
}
static bool lv2_aux_emit_cv(lv2d_effect_t *effect,lv2d_port_t *p) {
   if(!effect || !p || (!p->cv_output && !p->control_output) ||
      !p->symbol)return true;
   const double value=p->cv_output?p->cv_samples[0]:p->value;
   const gint64 now=g_get_monotonic_time();
   /* READY/reconciliation is asynchronous. Repeat a held CV snapshot
    * once per second so early output cannot be lost forever. */
   if(!isfinite(value) ||
      (p->aux_emitted && p->aux_previous==value &&
       now-p->aux_sent_us<G_USEC_PER_SEC))
      return true;
   rr_lv2_aux_frame_t event={.magic=RR_LV2_AUX_MAGIC,
                              .type=RR_LV2_AUX_CV,.cv_value=value};
   g_strlcpy(event.node,effect->id,sizeof(event.node));
   g_strlcpy(event.port,p->symbol,sizeof(event.port));
   if(!aux_frame_write(&event))return false;
   p->aux_emitted=true;p->aux_previous=value;p->aux_sent_us=now;
   return true;
}
static bool lv2_aux_emit_midi(lv2d_effect_t *effect,LV2_URID midi_type) {
   if(!effect || effect->midi_out<0 || !effect->atom_output)return true;
   const LV2_Atom_Sequence *seq=(const LV2_Atom_Sequence *)effect->atom_output;
   if(seq->atom.size<sizeof(seq->body) ||
      seq->atom.size>LV2D_MIDI_BUFFER-sizeof(LV2_Atom))return false;
   LV2_ATOM_SEQUENCE_FOREACH(seq,entry) {
      if(entry->body.type!=midi_type)continue;
      const uint8_t *bytes=(const uint8_t *)(entry+1);
      if(!rr_lv2_midi_short_valid(bytes,entry->body.size))continue;
      rr_lv2_aux_frame_t event={.magic=RR_LV2_AUX_MAGIC,
                                .type=RR_LV2_AUX_MIDI,
                                .midi_length=(uint8_t)entry->body.size};
      g_strlcpy(event.node,effect->id,sizeof(event.node));
      g_strlcpy(event.port,effect->midi_out_symbol,sizeof(event.port));
      memcpy(event.midi,bytes,event.midi_length);
      if(!aux_frame_write(&event))return false;
   }
   return true;
}
static bool decimal(const char *s,unsigned long *value) {
   if(!s || !*s)return false;
   errno=0;char *end=NULL;
   unsigned long n=strtoul(s,&end,10);
   if(errno || !end || *end)return false;
   *value=n;return true;
}
typedef struct {
   unsigned from,to;
} lv2d_edge_t;
typedef struct {
   unsigned from,to,type;
   char *source,*target;
} lv2d_aux_edge_t;
static bool unpack(const char *recipe,unsigned *rate,
                   lv2d_effect_t *effects,unsigned *count,
                   lv2d_edge_t *edges,unsigned *edge_count,
                   unsigned *first,unsigned *last,
                   lv2d_aux_edge_t *aux,unsigned *aux_count) {
   if(!recipe || strlen(recipe)>RR_LV2_RECIPE_MAX ||
      !g_str_has_prefix(recipe,"lv2v4|"))return false;
   gchar **f=g_strsplit(recipe,"|",-1);
   unsigned long hz=0,n=0,e=0,src=0,dst=0,aux_n=0;
   bool ok=f && f[1] && f[2] && f[3] && f[4] && f[5] &&
      decimal(f[1],&hz) && decimal(f[2],&n) &&
      decimal(f[3],&e) && decimal(f[4],&src) &&
      decimal(f[5],&dst) && f[6] && decimal(f[6],&aux_n) &&
      (hz==16000 || hz==44100 || hz==48000) &&
      n>0 && n<=RR_LV2_CHAIN_MAX && e<=RR_LV2_EDGE_MAX &&
      aux_n<=RR_LV2_EDGE_MAX &&
      src<=n && dst<n && g_strv_length(f)==7+2*n+2*e+5*aux_n;
   if(ok)for(unsigned i=0;i<n;i++) {
      const char *id=f[7+2*i],*encoded=f[8+2*i];
      if(!id || !*id || strlen(id)>=64 || !encoded || !*encoded) {
         ok=false;break;
      }
      for(const unsigned char *p=(const unsigned char *)id;*p;p++)
         if(!g_ascii_isalnum(*p) && *p!='_' && *p!='-')ok=false;
      for(unsigned j=0;j<i;j++)
         if(!strcmp(id,effects[j].id))ok=false;
      if(!ok)break;
      effects[i].id=g_strdup(id);
      effects[i].uri=g_uri_unescape_string(encoded,NULL);
      if(!effects[i].id || !effects[i].uri ||
         (!strstr(effects[i].uri,"://") &&
          !g_str_has_prefix(effects[i].uri,"urn:"))) {
         ok=false;break;
      }
   }
   unsigned incoming[RR_LV2_CHAIN_MAX]={0};
   if(ok)for(unsigned i=0;i<e;i++) {
      unsigned long from=0,to=0;
      if(!decimal(f[7+2*n+2*i],&from) ||
         !decimal(f[8+2*n+2*i],&to) ||
         from>=n || to>=n || from>=to) {
         ok=false;break;
      }
      edges[i]=(lv2d_edge_t){(unsigned)from,(unsigned)to};
      incoming[to]++;
      /* Host validates each edge, including the required topological order. */
      if(incoming[to]>RR_LV2_EDGE_MAX)ok=false;
   }
   if(ok)for(unsigned i=0;i<aux_n;i++) {
      const unsigned at=7+2*n+2*e+5*i;
      unsigned long from=0,to=0,type=0;
      if(!decimal(f[at],&from) || !decimal(f[at+1],&to) ||
         !decimal(f[at+2],&type) || from>=n || to>=n ||
         from>=to || (type!=RR_SIGNAL_NUMBER && type!=RR_SIGNAL_MIDI)) {
         ok=false;break;
      }
      aux[i].from=(unsigned)from;
      aux[i].to=(unsigned)to;
      aux[i].type=(unsigned)type;
      aux[i].source=g_uri_unescape_string(f[at+3],NULL);
      aux[i].target=g_uri_unescape_string(f[at+4],NULL);
      if(!aux[i].source || !aux[i].target ||
         (type==RR_SIGNAL_NUMBER &&
          (!g_str_has_prefix(aux[i].source,"cv:") ||
           !g_str_has_prefix(aux[i].target,"cv:"))) ||
         (type==RR_SIGNAL_MIDI &&
          (!g_str_has_prefix(aux[i].source,"midi:") ||
           !aux[i].source[5] ||
           !g_str_has_prefix(aux[i].target,"midi:") ||
           !aux[i].target[5]))) {
         ok=false;break;
      }
   }
   if(ok && ((src<n && incoming[src]) ||
             (n>1 && !e && !aux_n)))ok=false;
   if(ok){*rate=(unsigned)hz;*count=(unsigned)n;
          *edge_count=(unsigned)e;*first=(unsigned)src;*last=(unsigned)dst;
          *aux_count=(unsigned)aux_n;}
   g_strfreev(f);
   return ok;
}
static void effect_free(lv2d_effect_t *e) {
   if(e->instance) {
      if(e->activated)lilv_instance_deactivate(e->instance);
      lilv_instance_free(e->instance);
   }
   for(unsigned i=0;i<e->port_count;i++) {
      g_free(e->ports[i].symbol);
      g_free(e->ports[i].cv_samples);
   }
   g_free(e->atom_input);
   g_free(e->atom_output);
   g_free(e->midi_in_symbol);
   g_free(e->midi_out_symbol);
   g_free(e->id);g_free(e->uri);
}
static bool effect_load(lv2d_effect_t *e,LilvWorld *world,
                        const LilvPlugins *plugins,unsigned rate,
                        const LilvNode *audio,const LilvNode *control,
                        const LilvNode *cv,const LilvNode *input,
                        const LilvNode *output,const LilvNode *atom,
                        const LilvNode *midi,const LV2_Feature *const *features) {
   LilvNode *uri=lilv_new_uri(world,e->uri);
   const LilvPlugin *plugin=uri?lilv_plugins_get_by_uri(plugins,uri):NULL;
   lilv_node_free(uri);
   if(!plugin) {
      fprintf(stderr,"rrlv2dsp: missing LV2 plugin %s (%s)\n",e->id,e->uri);
      return false;
   }
   LilvNodes *required=lilv_plugin_get_required_features(plugin);
   bool supported=true;
   if(required) {
      LILV_FOREACH(nodes,it,required) {
         const char *feature=lilv_node_as_uri(lilv_nodes_get(required,it));
         if(!feature ||
            (strcmp(feature,LV2_URID__map) &&
             strcmp(feature,LV2_URID__unmap) &&
             strcmp(feature,LV2_OPTIONS__options) &&
             strcmp(feature,LV2_BUF_SIZE__boundedBlockLength)))supported=false;
      }
      lilv_nodes_free(required);
   }
   if(!supported) {
      fprintf(stderr,"rrlv2dsp: unsupported required host features: %s\n",e->id);
      return false;
   }
   e->port_count=lilv_plugin_get_num_ports(plugin);
   if(!e->port_count || e->port_count>LV2D_MAX_PORTS)return false;
   e->audio_in=e->audio_out=e->midi_in=e->midi_out=-1;
   for(uint32_t i=0;i<e->port_count;i++) {
      const LilvPort *p=lilv_plugin_get_port_by_index(plugin,i);
      const bool in=lilv_port_is_a(plugin,p,input);
      const bool out=lilv_port_is_a(plugin,p,output);
      if(in==out)return false;
      if(lilv_port_is_a(plugin,p,audio)) {
         int *slot=in?&e->audio_in:&e->audio_out;
         if(*slot>=0)return false;
         *slot=(int)i;
      } else if(lilv_port_is_a(plugin,p,atom)) {
         if(!lilv_port_supports_event(plugin,p,midi))return false;
         if(in) {
            if(e->midi_in>=0)return false;
            e->midi_in=(int)i;
            const LilvNode *sym=lilv_port_get_symbol(plugin,p);
            e->midi_in_symbol=sym?g_strdup(lilv_node_as_string(sym)):NULL;
            if(!e->midi_in_symbol)return false;
            e->atom_input=g_malloc0(LV2D_MIDI_BUFFER);
            if(!e->atom_input)return false;
         } else {
            if(e->midi_out>=0)return false;
            e->midi_out=(int)i;
            const LilvNode *sym=lilv_port_get_symbol(plugin,p);
            e->midi_out_symbol=sym?g_strdup(lilv_node_as_string(sym)):NULL;
            if(!e->midi_out_symbol)return false;
            e->atom_output=g_malloc0(LV2D_MIDI_BUFFER);
            if(!e->atom_output)return false;
         }
      } else if(lilv_port_is_a(plugin,p,control) ||
                lilv_port_is_a(plugin,p,cv)) {
         lv2d_port_t *c=&e->ports[i];
         const LilvNode *sym=lilv_port_get_symbol(plugin,p);
         c->symbol=sym?g_strdup(lilv_node_as_string(sym)):NULL;
         if(!c->symbol)return false;
         c->writable=in;
         c->cv_input=in && lilv_port_is_a(plugin,p,cv);
         c->cv_output=out && lilv_port_is_a(plugin,p,cv);
         c->control_input=in && lilv_port_is_a(plugin,p,control);
         c->control_output=out && lilv_port_is_a(plugin,p,control);
         if(lilv_port_is_a(plugin,p,cv)) {
            c->cv_samples=g_new0(float,LV2D_BLOCK);
            if(!c->cv_samples)return false;
         }
         LilvNode *def=NULL,*min=NULL,*max=NULL;
         lilv_port_get_range(plugin,p,&def,&min,&max);
         c->value=def?lilv_node_as_float(def):0.f;
         c->held_value=c->value;
         if(min){c->min=lilv_node_as_float(min);c->has_min=true;}
         if(max){c->max=lilv_node_as_float(max);c->has_max=true;}
         lilv_node_free(def);lilv_node_free(min);lilv_node_free(max);
      } else return false; /* Atom/MIDI, CV, stereo, unknown */
   }
   /* MIDI/CV-only generators need no audio sockets. The graph compiler
    * verifies their downstream typed connections and the last PCM sink. */
   e->instance=lilv_plugin_instantiate(plugin,rate,features);
   if(!e->instance)return false;
   for(uint32_t i=0;i<e->port_count;i++) {
      void *buffer=NULL;
      if((int)i==e->audio_in)buffer=e->input;
      else if((int)i==e->audio_out)buffer=e->output;
      else if((int)i==e->midi_in)buffer=e->atom_input;
      else if((int)i==e->midi_out)buffer=e->atom_output;
      else if(e->ports[i].cv_samples)buffer=e->ports[i].cv_samples;
      else buffer=&e->ports[i].value;
      lilv_instance_connect_port(e->instance,i,buffer);
   }
   lilv_instance_activate(e->instance);
   e->activated=true;
   return true;
}
static lv2d_port_t *cv_port(lv2d_effect_t *effect,
                              const char *pin,bool input) {
   if(!effect || !g_str_has_prefix(pin,"cv:"))return NULL;
   for(unsigned i=0;i<effect->port_count;i++) {
      lv2d_port_t *p=&effect->ports[i];
      if(p->symbol &&
         (input?(p->cv_input || p->control_input):
                (p->cv_output || p->control_output)) &&
         !strcmp(p->symbol,pin+3))return p;
   }
   return NULL;
}
/* Validate all private wires against the actually installed plugins. The
 * saved graph contract alone cannot guarantee a physical LV2 port exists. */
static bool aux_validate(lv2d_effect_t *effects,
                         const lv2d_aux_edge_t *edges,unsigned count) {
   for(unsigned i=0;i<count;i++) {
      const lv2d_aux_edge_t *e=&edges[i];
      if(e->type==RR_SIGNAL_MIDI) {
         if(effects[e->from].midi_out<0 ||
            effects[e->to].midi_in<0 ||
            strcmp(e->source+5,effects[e->from].midi_out_symbol) ||
            strcmp(e->target+5,effects[e->to].midi_in_symbol))
            return false;
      } else if(e->type==RR_SIGNAL_NUMBER) {
         if(!cv_port(&effects[e->from],e->source,false) ||
            !cv_port(&effects[e->to],e->target,true))return false;
      } else return false;
   }
   return true;
}
static void forward_midi(const lv2d_effect_t *from,
                         lv2d_effect_t *to,LV2_URID midi_urid) {
   if(!from->atom_output || to->midi_in<0)return;
   const LV2_Atom_Sequence *seq=(const LV2_Atom_Sequence *)from->atom_output;
   if(seq->atom.size<sizeof(seq->body) ||
      seq->atom.size>LV2D_MIDI_BUFFER-sizeof(LV2_Atom))return;
   LV2_ATOM_SEQUENCE_FOREACH(seq,event) {
      if(event->body.type!=midi_urid ||
         !rr_lv2_midi_short_valid((const uint8_t *)(event+1),
                                  event->body.size))continue;
      if(to->midi_pending>=LV2D_MIDI_PENDING)break;
      const unsigned at=to->midi_pending++;
      to->midi_lengths[at]=(uint8_t)event->body.size;
      memcpy(to->midi_bytes[at],event+1,event->body.size);
   }
}
static void command(const struct fwdsp_control_msg *cmd,
                    lv2d_effect_t *effects,unsigned count,
                    bool *running,bool *paused) {
   if(cmd->magic!=FWDSP_CTRL_MAGIC)return;
   if(cmd->type==FWDSP_CTRL_SHUTDOWN){*running=false;return;}
   if(cmd->type==FWDSP_CTRL_PAUSE){*paused=true;return;}
   if(cmd->type==FWDSP_CTRL_RESUME){*paused=false;return;}
   if(cmd->type==FWDSP_CTRL_FLUSH) {
      for(unsigned i=0;i<count;i++)effects[i].midi_pending=0;
      return;
   }
   if(cmd->type==FWDSP_CTRL_LV2_MIDI) {
      if(!memchr(cmd->record_user,0,sizeof(cmd->record_user)) ||
         !memchr(cmd->record_id,0,sizeof(cmd->record_id)) ||
         cmd->value<1 || cmd->value>3 ||
         !rr_lv2_midi_short_valid((const uint8_t *)cmd->record_file,
                                  cmd->value))return;
      for(unsigned i=0;i<count;i++) {
         lv2d_effect_t *e=&effects[i];
         if(strcmp(e->id,cmd->record_user))continue;
         if(e->midi_in<0 || !e->midi_in_symbol ||
            strcmp(e->midi_in_symbol,cmd->record_id) ||
            e->midi_pending>=LV2D_MIDI_PENDING)return;
         unsigned at=e->midi_pending++;
         e->midi_lengths[at]=cmd->value;
         memcpy(e->midi_bytes[at],cmd->record_file,cmd->value);
         return;
      }
      return;
   }
   if(cmd->type!=FWDSP_CTRL_SET_PROPERTY &&
      cmd->type!=FWDSP_CTRL_LV2_CV ||
      !memchr(cmd->record_user,0,sizeof(cmd->record_user)) ||
      !memchr(cmd->record_id,0,sizeof(cmd->record_id)))return;
   double value=0;
   memcpy(&value,cmd->record_file,sizeof(value));
   if(!isfinite(value) || fabs(value)>3.402823466e38)return;
   for(unsigned i=0;i<count;i++) {
      lv2d_effect_t *e=&effects[i];
      if(strcmp(e->id,cmd->record_user))continue;
      for(unsigned j=0;j<e->port_count;j++) {
         lv2d_port_t *c=&e->ports[j];
         if(!c->writable || !c->symbol ||
            strcmp(c->symbol,cmd->record_id) ||
            (cmd->type==FWDSP_CTRL_LV2_CV &&
             !c->cv_input && !c->control_input) ||
            (cmd->type==FWDSP_CTRL_SET_PROPERTY && c->cv_samples))continue;
         if((c->has_min && value<c->min) ||
            (c->has_max && value>c->max))return;
         c->value=(float)value;
         c->held_value=c->value;
         return;
      }
      return;
   }
}
int main(int argc,char **argv) {
   signal(SIGPIPE,SIG_IGN);
   const char *recipe=NULL,*describe=NULL;
   int control_fd=-1;
   bool list=false;
   for(int i=1;i<argc;i++) {
      if(!strcmp(argv[i],"-p") && i+1<argc)recipe=argv[++i];
      else if(!strcmp(argv[i],"-C") && i+1<argc)control_fd=atoi(argv[++i]);
      else if((!strcmp(argv[i],"-f") || !strcmp(argv[i],"-M") ||
               !strcmp(argv[i],"-P")) && i+1<argc)i++;
      else if(!strcmp(argv[i],"-T")){}
      else if(!strcmp(argv[i],"--list"))list=true;
      else if(!strcmp(argv[i],"--describe") && i+1<argc)
         describe=argv[++i];
      else if(!strcmp(argv[i],"--help")) {
         fprintf(stderr,"rrlv2dsp -T -M native -P proc.id -C 3 -p lv2v4|rate|nodes|pcm-edges|input|output|aux-edges|nodes...|edges...\n");
         return 0;
      } else {fprintf(stderr,"rrlv2dsp: unsupported argument\n");return 2;}
   }
   LilvWorld *world=lilv_world_new();
   if(!world)return 2;
   lilv_world_load_all(world);
   const LilvPlugins *plugins=lilv_world_get_all_plugins(world);
   if(list) {
      LILV_FOREACH(plugins,i,plugins) {
         const LilvPlugin *p=lilv_plugins_get(plugins,i);
         puts(lilv_node_as_uri(lilv_plugin_get_uri(p)));
      }
      lilv_world_free(world);
      return 0;
   }
   if(describe) {
      LilvNode *id=lilv_new_uri(world,describe);
      const LilvPlugin *plugin=id?lilv_plugins_get_by_uri(plugins,id):NULL;
      if(!plugin) {
         fprintf(stderr,"rrlv2dsp: unknown native LV2 URI: %s\n",describe);
         lilv_node_free(id);lilv_world_free(world);
         return 2;
      }
      LilvNode *audio=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#AudioPort");
      LilvNode *control=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#ControlPort");
      LilvNode *cv=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#CVPort");
      LilvNode *atom=lilv_new_uri(world,LV2_ATOM__AtomPort);
      LilvNode *midi=lilv_new_uri(world,LV2_MIDI__MidiEvent);
      LilvNode *input=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#InputPort");
      LilvNode *output=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#OutputPort");
      for(uint32_t i=0;i<lilv_plugin_get_num_ports(plugin);i++) {
         const LilvPort *p=lilv_plugin_get_port_by_index(plugin,i);
         const LilvNode *symbol=lilv_port_get_symbol(plugin,p);
         const char *kind=lilv_port_is_a(plugin,p,audio)?"pcm":
            (lilv_port_is_a(plugin,p,cv) ||
             lilv_port_is_a(plugin,p,control))?"number":
            (lilv_port_is_a(plugin,p,atom) &&
             lilv_port_supports_event(plugin,p,midi))?"midi":NULL;
         const char *direction=lilv_port_is_a(plugin,p,input)?"in":
            lilv_port_is_a(plugin,p,output)?"out":NULL;
         if(kind && direction && symbol)
            printf("%s\t%s\t%s\n",kind,direction,
                   lilv_node_as_string(symbol));
      }
      lilv_node_free(audio);lilv_node_free(control);lilv_node_free(cv);
      lilv_node_free(atom);lilv_node_free(midi);
      lilv_node_free(input);lilv_node_free(output);
      lilv_node_free(id);lilv_world_free(world);
      return 0;
   }
   lv2d_effect_t *effects=g_new0(lv2d_effect_t,RR_LV2_CHAIN_MAX);
   unsigned rate=0,count=0,edge_count=0,first=0,last=0,aux_count=0;
   lv2d_edge_t edges[RR_LV2_EDGE_MAX]={0};
   lv2d_aux_edge_t aux[RR_LV2_EDGE_MAX]={0};
   bool ready=false;
   lv2d_urid_registry_t registry={0}; /* survives every plugin teardown */
   if(!unpack(recipe,&rate,effects,&count,edges,&edge_count,
              &first,&last,aux,&aux_count))goto cleanup;
   LilvNode *audio=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#AudioPort");
   LilvNode *control=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#ControlPort");
   LilvNode *cv=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#CVPort");
   LilvNode *input=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#InputPort");
   LilvNode *output=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#OutputPort");
   if(!audio || !control || !cv || !input || !output) {
      lilv_node_free(audio);lilv_node_free(control);lilv_node_free(cv);
      lilv_node_free(input);lilv_node_free(output);
      goto cleanup;
   }
   registry.forward=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
   registry.reverse=g_ptr_array_new_with_free_func(g_free);
   LV2_URID_Map map={.handle=&registry,.map=lv2d_urid_map};
   LV2_URID_Unmap unmap={.handle=&registry,.unmap=lv2d_urid_unmap};
   LV2_Feature map_feature={.URI=LV2_URID__map,.data=&map};
   LV2_Feature unmap_feature={.URI=LV2_URID__unmap,.data=&unmap};
   /* Common LV2 instrument hosts advertise bounded block sizes and
    * an options array. We really do split each run() at LV2D_BLOCK and
    * allocate sequence buffers of LV2D_MIDI_BUFFER, so these guarantees
    * accurately describe execution rather than pretending fixed blocks. */
   const LV2_URID integer=lv2d_urid_map(&registry,LV2_ATOM__Int);
   const LV2_URID floating=lv2d_urid_map(&registry,LV2_ATOM__Float);
   const int32_t min_block=1,max_block=LV2D_BLOCK;
   const int32_t nominal_block=(int32_t)(rate/50u);
   const int32_t sequence_bytes=LV2D_MIDI_BUFFER;
   const float actual_rate=(float)rate;
   LV2_Options_Option options[]={
      {LV2_OPTIONS_INSTANCE,0,lv2d_urid_map(&registry,LV2_BUF_SIZE__minBlockLength),
       sizeof(min_block),integer,&min_block},
      {LV2_OPTIONS_INSTANCE,0,lv2d_urid_map(&registry,LV2_BUF_SIZE__maxBlockLength),
       sizeof(max_block),integer,&max_block},
      {LV2_OPTIONS_INSTANCE,0,lv2d_urid_map(&registry,LV2_BUF_SIZE__nominalBlockLength),
       sizeof(nominal_block),integer,&nominal_block},
      {LV2_OPTIONS_INSTANCE,0,lv2d_urid_map(&registry,LV2_BUF_SIZE__sequenceSize),
       sizeof(sequence_bytes),integer,&sequence_bytes},
      {LV2_OPTIONS_INSTANCE,0,lv2d_urid_map(&registry,LV2_PARAMETERS__sampleRate),
       sizeof(actual_rate),floating,&actual_rate},
      {0}
   };
   LV2_Feature options_feature={.URI=LV2_OPTIONS__options,.data=options};
   LV2_Feature bounded_feature={.URI=LV2_BUF_SIZE__boundedBlockLength,.data=NULL};
   const LV2_Feature *features[]={&map_feature,&unmap_feature,
                                  &options_feature,&bounded_feature,NULL};
   const LV2_URID midi_urid=lv2d_urid_map(&registry,LV2_MIDI__MidiEvent);
   const LV2_URID sequence_urid=lv2d_urid_map(&registry,LV2_ATOM__Sequence);
   LilvNode *atom=lilv_new_uri(world,LV2_ATOM__AtomPort);
   LilvNode *midi=lilv_new_uri(world,LV2_MIDI__MidiEvent);
   bool valid=atom && midi && midi_urid && sequence_urid;
   for(unsigned i=0;valid && i<count;i++) {
      if(!effect_load(&effects[i],world,plugins,rate,
                      audio,control,cv,input,output,
                      atom,midi,features)) {
         valid=false;break;
      }
   }
   lilv_node_free(audio);lilv_node_free(control);lilv_node_free(cv);
   lilv_node_free(input);lilv_node_free(output);
   lilv_node_free(atom);lilv_node_free(midi);
   if(valid && (effects[last].audio_out<0 ||
      (first<count && effects[first].audio_in<0)))valid=false;
   if(valid)for(unsigned e=0;e<edge_count;e++)
      if(effects[edges[e].from].audio_out<0 ||
         effects[edges[e].to].audio_in<0)valid=false;
   if(!valid || !aux_validate(effects,aux,aux_count)) {
      if(valid)fprintf(stderr,
         "rrlv2dsp: internal CV/MIDI pin missing or incompatible\n");
      goto cleanup;
   }
   fprintf(stderr,"RRREADY1 PLAYING\n");
   fflush(stderr);
   ready=true;
   bool running=true,paused=false;
   const bool synth=(first==count);
   const gint64 period_us=20000;
   gint64 next_tick_us=g_get_monotonic_time()+period_us;
   uint8_t pcm[LV2D_MAX_FRAME],produced[LV2D_MAX_FRAME];
   while(running) {
      struct pollfd fds[2]={{.fd=STDIN_FILENO,.events=POLLIN},
                             {.fd=control_fd,.events=POLLIN}};
      /* A monotonic deadline prevents continuous MIDI/CV traffic from
       * resetting the instrument clock and starving all audio output. */
      const gint64 now=g_get_monotonic_time();
      const int wait_ms=synth?
         (next_tick_us<=now?0:
          (int)MIN(20,(next_tick_us-now+999)/1000)):-1;
      int got=poll(fds,control_fd>=0?2:1,wait_ms);
      if(got<0){if(errno==EINTR)continue;break;}
      if(control_fd>=0 && (fds[1].revents&(POLLERR|POLLHUP|POLLNVAL)))
         break;
      if(control_fd>=0 && (fds[1].revents&POLLIN)) {
         struct fwdsp_control_msg msg={0};
         if(read_full(control_fd,&msg,sizeof(msg))!=1)break;
         command(&msg,effects,count,&running,&paused);
      }
      if(!running)break;
      if(!(fds[0].revents&POLLIN) && !synth) {
         if(fds[0].revents&(POLLERR|POLLHUP|POLLNVAL))break;
         continue;
      }
      uint32_t bytes=0;
      if(fds[0].revents&POLLIN) {
         uint8_t hdr[4];
         if(read_full(STDIN_FILENO,hdr,4)!=1)break;
         bytes=frame_length(hdr);
         if(!bytes || bytes>LV2D_MAX_FRAME || (bytes&1)) {
            fprintf(stderr,"rrlv2dsp: invalid PCM frame\n");
            break;
         }
         if(read_full(STDIN_FILENO,pcm,bytes)!=1)break;
         if(synth)bytes=0; /* Drain preroll, but use our own clock. */
      }
      if(synth && g_get_monotonic_time()>=next_tick_us) {
         bytes=(rate/50u)*sizeof(int16_t);
         memset(pcm,0,bytes);
         next_tick_us+=period_us;
         /* Missed deadlines do not create an uncontrolled catch-up burst. */
         if(next_tick_us<g_get_monotonic_time())
            next_tick_us=g_get_monotonic_time()+period_us;
      } else if(synth) {
         continue;
      } else if(!(fds[0].revents&POLLIN)) {
         if(fds[0].revents&(POLLERR|POLLHUP|POLLNVAL))break;
         continue;
      }
      if(paused)continue;
      const unsigned frames=bytes/2;
      for(unsigned pos=0;pos<frames;) {
         unsigned batch=frames-pos;
         if(batch>LV2D_BLOCK)batch=LV2D_BLOCK;
         for(unsigned k=0;k<count;k++) {
            lv2d_effect_t *effect=&effects[k];
            memset(effect->input,0,batch*sizeof(float));
            if(k==first)for(unsigned j=0;j<batch;j++) {
               const uint16_t raw=(uint16_t)pcm[2*(pos+j)] |
                  ((uint16_t)pcm[2*(pos+j)+1]<<8);
               effect->input[j]=(float)(int16_t)raw/32768.f;
            }
            for(unsigned e=0;e<edge_count;e++) {
               if(edges[e].to!=k)continue;
               const float *upstream=effects[edges[e].from].output;
               for(unsigned j=0;j<batch;j++)effect->input[j]+=upstream[j];
            }
            /* Allow deliberate mixing, but never overflow into undefined
             * plugin inputs when two upstream branches add together. */
            for(unsigned j=0;j<batch;j++) {
               if(!isfinite(effect->input[j]))effect->input[j]=0.f;
               if(effect->input[j]>1.f)effect->input[j]=1.f;
               if(effect->input[j]<-1.f)effect->input[j]=-1.f;
            }
            for(unsigned j=0;j<effect->port_count;j++) {
               lv2d_port_t *p=&effect->ports[j];
               if(p->cv_input)
                  for(unsigned f=0;f<batch;f++)p->cv_samples[f]=p->held_value;
               else if(p->writable && p->symbol)
                  p->value=p->held_value;
            }
            for(unsigned a=0;a<aux_count;a++) {
               const lv2d_aux_edge_t *e=&aux[a];
               if(e->to!=k || e->type!=RR_SIGNAL_NUMBER)continue;
               lv2d_port_t *source=cv_port(&effects[e->from],e->source,false);
               lv2d_port_t *target=cv_port(effect,e->target,true);
               if(!source || !target)continue; /* checked before READY */
               if(target->cv_input) {
                  for(unsigned j=0;j<batch;j++) {
                     const float v=source->cv_output?
                        source->cv_samples[j]:source->value;
                     target->cv_samples[j]+=isfinite(v)?v:0.f;
                  }
               } else {
                  const float v=source->cv_output?
                     source->cv_samples[0]:source->value;
                  target->value+=isfinite(v)?v:0.f;
               }
            }
            if(effect->midi_out>=0) {
               LV2_Atom_Sequence *seq=(LV2_Atom_Sequence *)effect->atom_output;
               seq->atom.type=sequence_urid;
               seq->atom.size=LV2D_MIDI_BUFFER-sizeof(LV2_Atom);
               seq->body.unit=0;
               seq->body.pad=0;
            }
            if(effect->midi_in>=0) {
               LV2_Atom_Sequence *seq=(LV2_Atom_Sequence *)effect->atom_input;
               seq->atom.type=sequence_urid;
               seq->atom.size=sizeof(LV2_Atom_Sequence_Body);
               seq->body.unit=0;
               seq->body.pad=0;
               for(unsigned m=0;m<effect->midi_pending;m++) {
                  union {
                     uint64_t alignment;
                     uint8_t bytes[sizeof(LV2_Atom_Event)+8];
                  } packet={0};
                  LV2_Atom_Event *event=(LV2_Atom_Event *)packet.bytes;
                  event->time.frames=0;
                  event->body.type=midi_urid;
                  event->body.size=effect->midi_lengths[m];
                  memcpy(packet.bytes+sizeof(LV2_Atom_Event),
                         effect->midi_bytes[m],effect->midi_lengths[m]);
                  (void)lv2_atom_sequence_append_event(seq,LV2D_MIDI_BUFFER,event);
               }
               effect->midi_pending=0;
            }
            lilv_instance_run(effect->instance,batch);
            for(unsigned j=0;j<effect->port_count;j++)
               if((effect->ports[j].cv_output ||
                   effect->ports[j].control_output) &&
                  !lv2_aux_emit_cv(effect,&effect->ports[j])) {
                  running=false;break;
               }
            if(!running || !lv2_aux_emit_midi(effect,midi_urid)) {
               running=false;break;
            }
            for(unsigned a=0;a<aux_count;a++) {
               const lv2d_aux_edge_t *e=&aux[a];
               if(e->from==k && e->type==RR_SIGNAL_MIDI)
                  forward_midi(effect,&effects[e->to],midi_urid);
            }
         }
         if(!running)break;
         const float *last_output=effects[last].output;
         for(unsigned j=0;j<batch;j++) {
            float v=last_output[j];
            if(!isfinite(v))v=0.f;
            if(v>0.99996948f)v=0.99996948f;
            if(v< -1.f)v=-1.f;
            const uint16_t sample=(uint16_t)(int16_t)lrintf(v*32768.f);
            produced[2*(pos+j)]=(uint8_t)sample;
            produced[2*(pos+j)+1]=(uint8_t)(sample>>8);
         }
         pos+=batch;
      }
      if(!running || !frame_write(produced,bytes))break;
   }
cleanup:
   if(!ready) {
      fprintf(stderr,"RRFAIL1 PLAYING\n");
      fflush(stderr);
   }
   for(unsigned i=0;i<RR_LV2_CHAIN_MAX;i++)effect_free(&effects[i]);
   /* Plugins can use the URID features during deactivate/free: release
    * the map only AFTER every instance has fully shut down. */
   if(registry.forward)g_hash_table_destroy(registry.forward);
   if(registry.reverse)g_ptr_array_free(registry.reverse,TRUE);
   for(unsigned i=0;i<RR_LV2_EDGE_MAX;i++) {
      g_free(aux[i].source);g_free(aux[i].target);
   }
   g_free(effects);
   lilv_world_free(world);
   return ready?0:2;
}
