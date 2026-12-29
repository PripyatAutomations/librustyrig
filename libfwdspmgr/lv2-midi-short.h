// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_LV2_MIDI_SHORT_H
#define RR_LV2_MIDI_SHORT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* MIDI 1.0 short messages only. No SysEx, running status, stream escape,
 * timestamps, or arbitrary serial data; MIDI pin payloads stay typed. */
static inline bool rr_lv2_midi_short_valid(const uint8_t *bytes,size_t len) {
   if(!bytes || !len || len>3 || bytes[0]<0x80)return false;
   const uint8_t status=bytes[0];
   unsigned expected=0;
   if(status<=0xEF)
      expected=(status&0xF0)==0xC0 || (status&0xF0)==0xD0?2:3;
   else switch(status) {
      case 0xF1: case 0xF3: expected=2;break;
      case 0xF2: expected=3;break;
      case 0xF6: case 0xF8: case 0xFA: case 0xFB:
      case 0xFC: case 0xFE: case 0xFF: expected=1;break;
      default:return false;
   }
   if(len!=expected)return false;
   for(size_t i=1;i<len;i++)if(bytes[i]&0x80)return false;
   return true;
}
#endif
