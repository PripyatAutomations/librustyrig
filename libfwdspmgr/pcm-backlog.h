//      This is part of rustyrig-fw. https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
#ifndef FWDSP_PCM_BACKLOG_H
#define FWDSP_PCM_BACKLOG_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
/* Latest 100 ms of decoded S16LE PCM. 16k/mono remains the
 * inexpensive default; 48k/stereo needs exactly six times the capacity.
 * Never evict a partial interleaved frame or collapse R into L. */
#define FWDSP_PCM_BACKLOG_BYTES 19200
struct fwdsp_pcm_backlog {
   uint8_t data[FWDSP_PCM_BACKLOG_BYTES];
   size_t len;
};
static inline void fwdsp_pcm_backlog_append_format(struct fwdsp_pcm_backlog *queue,
                                                   const void *data, size_t len,
                                                   unsigned sample_rate,
                                                   unsigned channels) {
   if (!queue || !data || !len || (channels != 1 && channels != 2) ||
       (sample_rate != 16000 && sample_rate != 44100 && sample_rate != 48000))
      return;
   const size_t frame_bytes = channels * sizeof(int16_t);
   if (len % frame_bytes || queue->len % frame_bytes) return;
   const size_t capacity = (sample_rate / 10u) * frame_bytes;
   if (!capacity || capacity > sizeof(queue->data)) return;
   const uint8_t *bytes = data;
   if (len >= capacity) {
      memcpy(queue->data, bytes + len - capacity, capacity);
      queue->len = capacity;
      return;
   }
   if (queue->len + len > capacity) {
      size_t discard = queue->len + len - capacity;
      /* A previous source format may have left too much buffered data. */
      if (discard > queue->len) discard = queue->len;
      memmove(queue->data, queue->data + discard, queue->len - discard);
      queue->len -= discard;
   }
   memcpy(queue->data + queue->len, bytes, len);
   queue->len += len;
}
static inline void fwdsp_pcm_backlog_append(struct fwdsp_pcm_backlog *queue,
                                            const void *data, size_t len) {
   fwdsp_pcm_backlog_append_format(queue, data, len, 16000, 1);
}
#endif
