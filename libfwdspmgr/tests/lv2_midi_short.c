// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdint.h>
#include <libfwdspmgr/lv2-midi-short.h>

int main(void) {
   static const uint8_t on[]={0x90,60,127};
   static const uint8_t off[]={0x80,60,0};
   static const uint8_t program[]={0xC1,12};
   static const uint8_t bend[]={0xE0,0,64};
   static const uint8_t clock[]={0xF8};
   static const uint8_t sysex[]={0xF0,1,0xF7};
   static const uint8_t invalid[]={0x90,0x90,127};
   static const uint8_t data[]={60,127};
   assert(rr_lv2_midi_short_valid(on,sizeof(on)));
   assert(rr_lv2_midi_short_valid(off,sizeof(off)));
   assert(rr_lv2_midi_short_valid(program,sizeof(program)));
   assert(rr_lv2_midi_short_valid(bend,sizeof(bend)));
   assert(rr_lv2_midi_short_valid(clock,sizeof(clock)));
   assert(!rr_lv2_midi_short_valid(sysex,sizeof(sysex)));
   assert(!rr_lv2_midi_short_valid(invalid,sizeof(invalid)));
   assert(!rr_lv2_midi_short_valid(data,sizeof(data)));
   assert(!rr_lv2_midi_short_valid(on,2));
   assert(!rr_lv2_midi_short_valid(NULL,0));
   return 0;
}
