// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <string.h>
#include <libfwdspmgr/lv2-aux-frame.h>
int main(void) {
   rr_lv2_aux_frame_t event={.magic=RR_LV2_AUX_MAGIC,
                              .type=RR_LV2_AUX_CV,.cv_value=0.75};
   strcpy(event.node,"osc");
   strcpy(event.port,"cutoff");
   assert(rr_lv2_aux_valid(&event));
   event.type=RR_LV2_AUX_MIDI;
   event.midi_length=3;
   event.midi[0]=0x90;
   event.midi[1]=60;
   event.midi[2]=127;
   assert(rr_lv2_aux_valid(&event));
   event.midi_length=4;
   assert(!rr_lv2_aux_valid(&event));
   event.midi_length=3;
   event.type=RR_LV2_AUX_CV;
   event.cv_value=__builtin_nan("");
   assert(!rr_lv2_aux_valid(&event));
   event.cv_value=0.0;
   event.node[0]=0;
   assert(!rr_lv2_aux_valid(&event));
   return 0;
}
