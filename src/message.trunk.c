/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/message.trunk.h>
#include <glib.h>
#include <string.h>
bool rr_message_trunk_configure(rr_message_trunk_t *t,
   const char *local,const char *remote,const char *endpoint) {
   if(!t || !local || !remote || !endpoint ||
      !*local || strlen(local)>=sizeof(t->local_block) ||
      !*endpoint || strlen(endpoint)>64 ||
      !g_uuid_string_is_valid(remote))
      return false;
   for(const char *p=local;*p;p++)
      if(!g_ascii_isalnum(*p) && *p!='.' && *p!='_' && *p!='-')
         return false;
   for(const char *p=endpoint;*p;p++)
      if(!g_ascii_isalnum(*p) && *p!='.' && *p!='_' && *p!='-')
         return false;
   rr_message_trunk_t next={0};
   g_strlcpy(next.local_block,local,sizeof(next.local_block));
   /* Canonical UUID comparison keeps a valid uppercase config from
    * failing against the mesh's lowercase authenticated origin. */
   for(guint i=0;i<36u;i++)
      next.remote_node[i]=g_ascii_tolower(remote[i]);
   next.remote_node[36]=0;
   g_strlcpy(next.endpoint,endpoint,sizeof(next.endpoint));
   g_snprintf(next.topic,sizeof(next.topic),"user.trunk.%s",endpoint);
   *t=next; /* Binding starts inactive until host authorization succeeds. */
   return true;
}
void rr_message_trunk_set_active(rr_message_trunk_t *t,bool active) {
   if(!t)return;
   /* Authorization can enable only an already validated peer binding.
    * Unconfigured zero-state trunks must never appear transport-ready. */
   t->active=active && t->local_block[0] && t->endpoint[0] &&
             g_uuid_string_is_valid(t->remote_node) &&
             g_str_has_prefix(t->topic,"user.trunk.") &&
             !strcmp(t->topic+strlen("user.trunk."),t->endpoint);
}
static bool payload_valid(const void *p,gsize n) {
   return p && n && n<=RR_AG_MESSAGE_MAX_BYTES &&
      !memchr(p,0,n) && g_utf8_validate(p,n,NULL);
}
bool rr_message_trunk_forward(const rr_message_trunk_t *t,
   const char *destination,guint32 socket,guint32 signal,
   const void *payload,gsize bytes,rr_message_trunk_send_fn enqueue,void *user) {
   if(!t || !t->active || !destination || !enqueue ||
      strcmp(destination,t->local_block) ||
      socket!=RR_MSG_PORT_MESSAGE || signal!=RR_AG_SIGNAL_MESSAGE ||
      !payload_valid(payload,bytes))return false;
   char body[RR_AG_MESSAGE_MAX_BYTES+1u];
   memcpy(body,payload,bytes);
   body[bytes]=0;
   return enqueue(t->remote_node,t->topic,body,user);
}
gsize rr_message_trunk_ingest(const rr_message_trunk_t *t,
   const char *origin,const char *topic,const void *payload,gsize bytes,
   const rr_audio_graph_t *graph,rr_audio_graph_typed_receive_fn receive,
   void *user) {
   if(!t || !t->active || !origin || !topic || !graph || !receive ||
      g_ascii_strcasecmp(t->remote_node,origin) || strcmp(t->topic,topic) ||
      !payload_valid(payload,bytes))return 0;
   return rr_audio_graph_port_emit(graph,t->local_block,
      t->paired?RR_MSG_PORT_PAIR_OUT:RR_MSG_PORT_MESSAGE,
      RR_AG_SIGNAL_MESSAGE,payload,bytes,receive,user);
}
