// SPDX-License-Identifier: GPL-2.0-only
/* rrlv2dsp: isolated native LV2 audio processor. Initial v1 contract:
 * one mono AudioPort in/out, float ControlPorts, one effect per process.
 * Parent owns PCM routing, authorization, PTT, and worker supervision.
 * This binary shares fwdsp's framed S16LE stdin/stdout, fd3 control,
 * and RRREADY1/RRFAIL1 lifecycle handshake, but never links GStreamer. */
#define _POSIX_C_SOURCE 200809L
#include <lilv/lilv.h>
#include <libfwdspmgr/fwdsp-mgr.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define LV2D_MAX_PORTS 256u
#define LV2D_MAX_FRAME 65536u
#define LV2D_BLOCK 1024u
typedef struct {
   char *symbol;
   float value,min,max;
   bool writable,has_min,has_max;
} lv2d_port_t;

static int read_full(int fd,void *buffer,size_t len) {
   uint8_t *p=buffer;
   while(len) {
      ssize_t n=read(fd,p,len);
      if(n==0)return 0;
      if(n<0) {if(errno==EINTR)continue;return -1;}
      p+=n;len-=(size_t)n;
   }
   return 1;
}
static bool write_full(int fd,const void *buffer,size_t len) {
   const uint8_t *p=buffer;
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
static bool frame_write(const void *data,uint32_t bytes) {
   uint8_t hdr[4]={(uint8_t)(bytes>>24),(uint8_t)(bytes>>16),
                   (uint8_t)(bytes>>8),(uint8_t)bytes};
   return write_full(STDOUT_FILENO,hdr,4) &&
          write_full(STDOUT_FILENO,data,bytes);
}
static bool decimal_rate(const char *s,unsigned *rate) {
   if(!s || !*s)return false;
   char *end=NULL;
   errno=0;
   unsigned long v=strtoul(s,&end,10);
   if(errno || !end || *end || (v!=16000 && v!=44100 && v!=48000))
      return false;
   *rate=(unsigned)v;
   return true;
}
static bool unpack_recipe(const char *s,unsigned *rate,
                          char **instance,char **uri) {
   if(!s || strncmp(s,"lv2v1|",6))return false;
   char *copy=strdup(s+6);
   if(!copy)return false;
   char *a=copy,*b=strchr(a,'|');
   if(!b){free(copy);return false;}
   *b++=0;
   char *c=strchr(b,'|');
   if(!c){free(copy);return false;}
   *c++=0;
   if(!decimal_rate(a,rate) || !*b || strlen(b)>=64 || !*c ||
      strchr(c,'|')) {free(copy);return false;}
   for(const unsigned char *p=(const unsigned char *)b;*p;p++)
      if(!((*p>='a'&&*p<='z') || (*p>='A'&&*p<='Z') ||
           (*p>='0'&&*p<='9') || *p=='_' || *p=='-')) {
         free(copy);return false;
      }
   /* Decode the canonical LV2 plugin URI without adding a second alias. */
   char *decoded=g_uri_unescape_string(c,NULL);
   if(!decoded || (!strstr(decoded,"://") &&
                   !g_str_has_prefix(decoded,"urn:"))) {
      g_free(decoded);free(copy);return false;
   }
   *instance=strdup(b);
   *uri=decoded;
   free(copy);
   return *instance!=NULL;
}
static void control_message(const struct fwdsp_control_msg *cmd,
                            const char *node,lv2d_port_t *ports,
                            unsigned count,bool *running,bool *paused) {
   if(cmd->magic!=FWDSP_CTRL_MAGIC)return;
   if(cmd->type==FWDSP_CTRL_SHUTDOWN){*running=false;return;}
   if(cmd->type==FWDSP_CTRL_PAUSE){*paused=true;return;}
   if(cmd->type==FWDSP_CTRL_RESUME){*paused=false;return;}
   /* This first version has no internal frame queue to flush. */
   if(cmd->type==FWDSP_CTRL_FLUSH)return;
   if(cmd->type!=FWDSP_CTRL_SET_PROPERTY ||
      !memchr(cmd->record_user,0,sizeof(cmd->record_user)) ||
      !memchr(cmd->record_id,0,sizeof(cmd->record_id)) ||
      strcmp(cmd->record_user,node))return;
   double v=0;
   memcpy(&v,cmd->record_file,sizeof(v));
   if(!isfinite(v) || fabs(v)>3.402823466e38)return;
   for(unsigned i=0;i<count;i++) {
      lv2d_port_t *p=&ports[i];
      if(!p->writable || !p->symbol ||
         strcmp(p->symbol,cmd->record_id))continue;
      if((p->has_min && v<p->min) ||
         (p->has_max && v>p->max))return;
      p->value=(float)v;
      return;
   }
}
int main(int argc,char **argv) {
   /* Broken supervisor pipes must return EPIPE rather than terminate the
    * worker unexpectedly in the middle of cleanup. */
   signal(SIGPIPE,SIG_IGN);
   const char *recipe=NULL;
   int control_fd=-1;
   bool list=false;
   for(int i=1;i<argc;i++) {
      if(!strcmp(argv[i],"-p") && i+1<argc)recipe=argv[++i];
      else if(!strcmp(argv[i],"-C") && i+1<argc)
         control_fd=atoi(argv[++i]);
      else if((!strcmp(argv[i],"-f") || !strcmp(argv[i],"-M") ||
               !strcmp(argv[i],"-P")) && i+1<argc)i++;
      else if(!strcmp(argv[i],"-T")) { /* native processor role */ }
      else if(!strcmp(argv[i],"--list"))list=true;
      else if(!strcmp(argv[i],"--help")) {
         fprintf(stderr,"rrlv2dsp -T -M native -P proc.id -C 3 -p lv2v1|rate|node|uri\n");
         return 0;
      } else {fprintf(stderr,"rrlv2dsp: unsupported argument\n");return 2;}
   }
   if(list) {
      LilvWorld *catalog=lilv_world_new();
      if(!catalog)return 2;
      lilv_world_load_all(catalog);
      const LilvPlugins *plugins=lilv_world_get_all_plugins(catalog);
      LILV_FOREACH(plugins,i,plugins) {
         const LilvPlugin *p=lilv_plugins_get(plugins,i);
         puts(lilv_node_as_uri(lilv_plugin_get_uri(p)));
      }
      lilv_world_free(catalog);
      return 0;
   }
   int exit_status=2;
   unsigned rate=0;
   char *node=NULL,*uri=NULL;
   if(!unpack_recipe(recipe,&rate,&node,&uri))goto fail;
   LilvWorld *world=lilv_world_new();
   if(!world)goto fail;
   lilv_world_load_all(world);
   LilvNode *plugin_uri=lilv_new_uri(world,uri);
   const LilvPlugins *plugins=lilv_world_get_all_plugins(world);
   const LilvPlugin *plugin=plugin_uri?
      lilv_plugins_get_by_uri(plugins,plugin_uri):NULL;
   if(!plugin) {fprintf(stderr,"rrlv2dsp: LV2 plugin URI unavailable: %s\n",uri);goto cleanup;}
   LilvNodes *required=lilv_plugin_get_required_features(plugin);
   if(required && lilv_nodes_size(required)) {
      fprintf(stderr,"rrlv2dsp: plugin requires unsupported LV2 host features\n");
      lilv_nodes_free(required);goto cleanup;
   }
   lilv_nodes_free(required);
   const uint32_t count=lilv_plugin_get_num_ports(plugin);
   if(!count || count>LV2D_MAX_PORTS)goto cleanup;
   LilvNode *audio=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#AudioPort");
   LilvNode *control=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#ControlPort");
   LilvNode *in=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#InputPort");
   LilvNode *out=lilv_new_uri(world,"http://lv2plug.in/ns/lv2core#OutputPort");
   if(!audio || !control || !in || !out) {
      lilv_node_free(audio);lilv_node_free(control);
      lilv_node_free(in);lilv_node_free(out);
      goto cleanup;
   }
   lv2d_port_t ports[LV2D_MAX_PORTS]={0};
   int audio_in=-1,audio_out=-1;
   bool valid=true;
   for(uint32_t i=0;i<count;i++) {
      const LilvPort *p=lilv_plugin_get_port_by_index(plugin,i);
      const bool input=lilv_port_is_a(plugin,p,in);
      const bool output=lilv_port_is_a(plugin,p,out);
      if(input==output){valid=false;break;}
      if(lilv_port_is_a(plugin,p,audio)) {
         int *slot=input?&audio_in:&audio_out;
         if(*slot>=0){valid=false;break;}
         *slot=(int)i;
      } else if(lilv_port_is_a(plugin,p,control)) {
         const LilvNode *sym=lilv_port_get_symbol(plugin,p);
         ports[i].symbol=sym?strdup(lilv_node_as_string(sym)):NULL;
         ports[i].writable=input;
         LilvNode *def=NULL,*min=NULL,*max=NULL;
         lilv_port_get_range(plugin,p,&def,&min,&max);
         ports[i].value=def?lilv_node_as_float(def):0.f;
         if(min){ports[i].min=lilv_node_as_float(min);ports[i].has_min=true;}
         if(max){ports[i].max=lilv_node_as_float(max);ports[i].has_max=true;}
         lilv_node_free(def);lilv_node_free(min);lilv_node_free(max);
         if(!ports[i].symbol){valid=false;break;}
      } else {valid=false;break;}
   }
   if(!valid || audio_in<0 || audio_out<0) {
      fprintf(stderr,"rrlv2dsp: requires exactly one mono audio input/output and scalar control ports\n");
      goto ports_cleanup;
   }
   LilvInstance *instance=lilv_plugin_instantiate(plugin,rate,NULL);
   if(!instance){fprintf(stderr,"rrlv2dsp: plugin instantiation failed\n");goto ports_cleanup;}
   float audio_input[LV2D_BLOCK]={0},audio_output[LV2D_BLOCK]={0};
   for(uint32_t i=0;i<count;i++) {
      lilv_instance_connect_port(instance,i,
         (int)i==audio_in?audio_input:
         (int)i==audio_out?audio_output:&ports[i].value);
   }
   lilv_instance_activate(instance);
   fprintf(stderr,"RRREADY1 PLAYING\n");
   fflush(stderr);

   bool running=true,paused=false;
   uint8_t pcm[LV2D_MAX_FRAME];
   uint8_t produced[LV2D_MAX_FRAME];
   while(running) {
      struct pollfd pending[2]={
         {.fd=STDIN_FILENO,.events=POLLIN},
         {.fd=control_fd,.events=POLLIN}
      };
      int n=poll(pending,control_fd>=0?2:1,-1);
      if(n<0){if(errno==EINTR)continue;break;}
      if(control_fd>=0 && (pending[1].revents&(POLLERR|POLLHUP|POLLNVAL)))
         break;
      if(control_fd>=0 && (pending[1].revents&POLLIN)) {
         struct fwdsp_control_msg msg={0};
         int got=read_full(control_fd,&msg,sizeof(msg));
         if(got!=1)break;
         control_message(&msg,node,ports,count,&running,&paused);
      }
      if(!running)break;
      if(!(pending[0].revents&POLLIN)) {
         if(pending[0].revents&(POLLERR|POLLHUP|POLLNVAL))break;
         continue;
      }
      uint8_t header[4];
      if(read_full(STDIN_FILENO,header,4)!=1)break;
      uint32_t bytes=frame_length(header);
      /* Header flags/tap frames and unsupported sample formats are
       * prohibited: this worker handles S16LE mono only. */
      if(!bytes || bytes>LV2D_MAX_FRAME || (bytes&1)) {
         fprintf(stderr,"rrlv2dsp: invalid PCM frame\n");break;
      }
      if(read_full(STDIN_FILENO,pcm,bytes)!=1)break;
      if(paused)continue; /* fail closed; no stale output during clock edit */
      const unsigned frames=bytes/2;
      for(unsigned pos=0;pos<frames;) {
         unsigned batch=frames-pos;
         if(batch>LV2D_BLOCK)batch=LV2D_BLOCK;
         for(unsigned j=0;j<batch;j++) {
            const uint16_t raw=(uint16_t)pcm[2*(pos+j)] |
               ((uint16_t)pcm[2*(pos+j)+1]<<8);
            audio_input[j]=(float)(int16_t)raw/32768.f;
         }
         lilv_instance_run(instance,batch);
         for(unsigned j=0;j<batch;j++) {
            float sample=audio_output[j];
            if(!isfinite(sample))sample=0.f;
            if(sample>0.99996948f)sample=0.99996948f;
            if(sample< -1.f)sample=-1.f;
            const uint16_t value=(uint16_t)(int16_t)lrintf(sample*32768.f);
            produced[2*(pos+j)]=(uint8_t)value;
            produced[2*(pos+j)+1]=(uint8_t)(value>>8);
         }
         pos+=batch;
      }
      if(!frame_write(produced,bytes))break;
   }
   lilv_instance_deactivate(instance);
   lilv_instance_free(instance);
   exit_status=0;
ports_cleanup:
   for(uint32_t i=0;i<count;i++)free(ports[i].symbol);
   lilv_node_free(audio);lilv_node_free(control);
   lilv_node_free(in);lilv_node_free(out);
cleanup:
   if(exit_status!=0) {
      fprintf(stderr,"RRFAIL1 PLAYING\n");
      fflush(stderr);
   }
   lilv_node_free(plugin_uri);
   lilv_world_free(world);
   free(node);g_free(uri);
   return exit_status;
fail:
   fprintf(stderr,"RRFAIL1 PLAYING\n");
   fprintf(stderr,"rrlv2dsp: malformed native LV2 recipe\n");
   free(node);g_free(uri);
   return 2;
}
