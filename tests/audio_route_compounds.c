// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/audio.route.model.h>
#include <glib.h>
#include <assert.h>
#include <string.h>
int main(void) {
   rr_audio_route_document_t *doc=g_new0(rr_audio_route_document_t,1);
   rr_audio_route_document_init(doc);
   assert(rr_audio_route_page_move(doc,"local.source",1));
   unsigned dedicated=0;
   assert(rr_audio_route_page_add(doc,"other","",&dedicated));
   assert(rr_audio_route_page_move(doc,"local.saved",dedicated));
   unsigned old_pair=0;
   assert(rr_audio_route_trunk_add(doc,1,300.,200.,&old_pair));
   const char *blocks[]={"local.source","local.hidden"};
   char *baseline=rr_audio_route_document_format(doc);
   assert(baseline);
   unsigned child=0,pair=0;
   char reason[256]={0};
   assert(rr_audio_route_compound_page(doc,1,"Receive Mixer",
      blocks,G_N_ELEMENTS(blocks),120.,100.,&child,&pair,reason,sizeof(reason)));
   assert(child>1 && pair==old_pair+1);
   rr_audio_route_document_t *undone=g_new0(rr_audio_route_document_t,1);
   assert(rr_audio_route_document_parse(baseline,undone,reason,sizeof(reason)));
   assert(undone->trunk_count==old_pair+1);
   assert(undone->page_count==2);
   g_free(undone);
   g_free(baseline);
   assert(doc->trunks[pair].compound_page==child);
   assert(doc->trunks[pair].page[0]==1 && doc->trunks[pair].page[1]==child);
   assert(doc->trunks[old_pair].page[0]==child &&
          doc->trunks[old_pair].page[1]==child);
   assert(rr_audio_route_page_of(doc,"local.hidden")==child);
   assert(rr_audio_route_page_of(doc,"local.saved")==dedicated);
   assert(rr_audio_route_compound_shape_set(doc,pair,9));
   assert(!rr_audio_route_compound_shape_set(doc,pair,12));
   rr_audio_route_face_control_t ctl={.kind=0,.x=64.,.y=192.};
   g_strlcpy(ctl.id,"control.gain",sizeof(ctl.id));
   g_strlcpy(ctl.label,"Gain",sizeof(ctl.label));
   assert(rr_audio_route_compound_control_put(doc,pair,&ctl));
   ctl.y=204.;
   assert(rr_audio_route_compound_control_put(doc,pair,&ctl));
   assert(doc->trunks[pair].face_control_count==1);
   assert(!rr_audio_route_trunk_remove(doc,pair));
   char *saved=rr_audio_route_document_format(doc);
   assert(saved);
   rr_audio_route_document_t *read=g_new0(rr_audio_route_document_t,1);
   assert(rr_audio_route_document_parse(saved,read,reason,sizeof(reason)));
   assert(read->trunks[pair].compound_page==child);
   assert(read->trunks[pair].compound_shape==9);
   assert(read->trunks[pair].face_control_count==1);
   assert(!strcmp(read->trunks[pair].face_controls[0].id,"control.gain"));
   assert(read->trunks[pair].face_controls[0].y==204.);
   /* Broken parent/child metadata must be refused before APPLY. */
   read->trunks[pair].compound_page=dedicated;
   assert(!rr_audio_route_document_format(read));
   g_free(read);
   read=g_new0(rr_audio_route_document_t,1);
   assert(rr_audio_route_document_parse(saved,read,reason,sizeof(reason)));
   assert(rr_audio_route_compound_control_remove(read,pair,"control.gain"));
   assert(read->trunks[pair].face_control_count==0);
   unsigned grandchild=0,nested=0;
   assert(rr_audio_route_compound_page(read,child,"Filter",
      NULL,0,120.,100.,&grandchild,&nested,reason,sizeof(reason)));
   assert(read->trunks[pair].page[1]==child); /* enclosing B stays put */
   assert(read->trunks[nested].page[1]==grandchild);
   g_free(saved);g_free(read);g_free(doc);
   return 0;
}
