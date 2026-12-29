// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_LV2_AUX_FRAME_H
#define RR_LV2_AUX_FRAME_H
/* Private worker->supervisor typed event payload. Framed using the
 * processor-only FWDSP_FRAME_STREAM_HEADER bit, not S16LE PCM. Explicit
 * identifiers preserve the INSIDE boundary; a child cannot name a parent
 * graph endpoint or authorize its own publication. */
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <libfwdspmgr/lv2-midi-short.h>
#define RR_LV2_AUX_MAGIC 0x4c564131u /* LVA1 */
#define RR_LV2_AUX_CV 2u
#define RR_LV2_AUX_MIDI 9u
typedef struct rr_lv2_aux_frame {
   uint32_t magic;
   uint32_t type;
   char node[64];
   char port[64]; /* exact LV2 symbol without cv:/midi: prefix */
   double cv_value;
   uint8_t midi_length;
   uint8_t midi[3];
   uint8_t reserved[4];
} rr_lv2_aux_frame_t;
static inline int rr_lv2_aux_valid(const rr_lv2_aux_frame_t *p) {
   if(!p || p->magic!=RR_LV2_AUX_MAGIC ||
      !memchr(p->node,0,sizeof(p->node)) ||
      !memchr(p->port,0,sizeof(p->port)) ||
      !p->node[0] || !p->port[0])return 0;
   if(p->type==RR_LV2_AUX_CV)return isfinite(p->cv_value);
   if(p->type==RR_LV2_AUX_MIDI)
      return rr_lv2_midi_short_valid(p->midi,p->midi_length);
   return 0;
}
#endif
