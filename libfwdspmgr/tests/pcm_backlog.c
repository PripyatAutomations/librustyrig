// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
#include <assert.h>
#include <stdio.h>
#include <libfwdspmgr/pcm-backlog.h>
int main(void) {
   struct fwdsp_pcm_backlog queue = {0};
   uint8_t samples[8000];

   for (unsigned i = 0; i < sizeof(samples); i++) {
      samples[i] = i % 251;
   }

   fwdsp_pcm_backlog_append(&queue, samples, 1000);
   fwdsp_pcm_backlog_append(&queue, samples + 1000, 1000);
   fwdsp_pcm_backlog_append(&queue, samples + 2000, 2000);
   assert(queue.len == 3200 && !memcmp(queue.data, samples + 800, 3200));
   fwdsp_pcm_backlog_append(&queue, samples, 8000);
   assert(queue.len == 3200 && !memcmp(queue.data, samples + 4800, 3200));
   fwdsp_pcm_backlog_append(&queue, samples, 1);
   assert(queue.len == 3200);
   /* Native HQ retains the same 100 ms window per decoded channel,
    * with correct frame alignment and no loss of right-channel data. */
   uint8_t hq[22000];
   for (unsigned i=0;i<sizeof(hq);i++) hq[i]=(uint8_t)(i%239);
   queue.len=0;
   fwdsp_pcm_backlog_append_format(&queue,hq,19200,48000,2);
   assert(queue.len==19200 && !memcmp(queue.data,hq,19200));
   fwdsp_pcm_backlog_append_format(&queue,hq+19200,800,48000,2);
   assert(queue.len==19200 && !memcmp(queue.data,hq+800,18400));
   assert(!memcmp(queue.data+18400,hq+19200,800));
   fwdsp_pcm_backlog_append_format(&queue,hq,799,48000,2);
   assert(queue.len==19200); /* Reject partial stereo frames. */
   queue.len=0;
   fwdsp_pcm_backlog_append_format(&queue,hq,11000,48000,1);
   assert(queue.len==9600 && !memcmp(queue.data,hq+1400,9600));
   queue.len=0;
   fwdsp_pcm_backlog_append_format(&queue,hq,11000,44100,1);
   assert(queue.len==8820 && !memcmp(queue.data,hq+2180,8820));
   puts("PASS: codec-independent decoded PCM recovery retains the newest 100ms without splitting samples");
}
