//      This is part of rustyrig-fw. https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/iq.h>
#include <math.h>
#include <string.h>

static bool format_valid(rr_iq_format_t format) {
   return format == RR_IQ_CU8 || format == RR_IQ_CS16 || format == RR_IQ_CF32;
}

bool rr_iq_stream_valid(const rr_iq_stream_desc_t *stream) {
   return stream && stream->sample_rate_hz && stream->channels && format_valid(stream->format) && stream->bandwidth_hz &&
          stream->bandwidth_hz <= stream->sample_rate_hz;
}

bool rr_slice_fits(const rr_iq_stream_desc_t *source, const rr_slice_request_t *slice) {
   if (!rr_iq_stream_valid(source) || !slice || !format_valid(slice->output_format) || !slice->bandwidth_hz || !slice->output_rate_hz ||
       slice->output_rate_hz < slice->bandwidth_hz || slice->bandwidth_hz > source->bandwidth_hz) {
      return false;
   }

   /* These are occupied-bandwidth checks, not a substitute for anti-alias filter transition guards, device limits or actual DSP planning. */
   return rr_slice_can_tune(source, slice, slice->center_hz);
}

bool rr_slice_can_tune(const rr_iq_stream_desc_t *source, const rr_slice_request_t *slice, uint64_t target_hz) {
   if (!rr_iq_stream_valid(source) || !slice || !target_hz || !format_valid(slice->output_format) || !slice->bandwidth_hz || !slice->output_rate_hz ||
       slice->output_rate_hz < slice->bandwidth_hz || slice->bandwidth_hz > source->bandwidth_hz) {
      return false;
   }
   /* Only the slice's digital center is tunable. The physical capture center and guard-band reservation are immutable in this operation. */
   uint64_t delta = source->center_hz >= target_hz ? source->center_hz - target_hz : target_hz - source->center_hz;

   return delta <= (source->bandwidth_hz - slice->bandwidth_hz) / 2;
}

size_t rr_iq_bytes_per_frame(const rr_iq_stream_desc_t *stream) {
   if (!rr_iq_stream_valid(stream)) {
      return 0;
   }
   size_t component = stream->format == RR_IQ_CU8 ? 1 : stream->format == RR_IQ_CS16 ? 2 : 4;

   /* One complex sample carries both I and Q, per channel. */
   if (stream->channels > SIZE_MAX / (2 * component)) {
      return 0;
   }

   return (size_t)stream->channels * 2 * component;
}

bool rr_iq_chunk_valid(const rr_iq_stream_desc_t *stream, const rr_iq_chunk_desc_t *chunk) {
   size_t bpf = rr_iq_bytes_per_frame(stream);

   if (!bpf || !chunk || !chunk->frames || !chunk->encoded_bytes || !chunk->raw_bytes || chunk->encoded_bytes > RR_IQ_MAX_CHUNK_BYTES ||
       chunk->raw_bytes > RR_IQ_MAX_CHUNK_BYTES || chunk->frames > RR_IQ_MAX_CHUNK_BYTES / bpf || chunk->raw_bytes != chunk->frames * bpf ||
       chunk->first_sample > UINT64_MAX - chunk->frames) {
      return false;
   }

   switch (chunk->codec) {
      case RR_IQ_CODEC_RAW: {
         return chunk->encoded_bytes == chunk->raw_bytes;
      }
      case RR_IQ_CODEC_LZ4:
      case RR_IQ_CODEC_ZSTD: {
         return true;
      }
      case RR_IQ_CODEC_DELTA_ZSTD: {
         /* Avoid bit-irreversible float transformations. */
         return stream->format == RR_IQ_CS16;
      }
      default: {
         return false;
      }
   }
}

/* These are sample-domain adapters, not 16 kHz audio resamplers. */
size_t rr_iq_split(const rr_iq_buffer_t *input, float *i, float *q,
                   size_t capacity, rr_iq_real_frame_t *i_view,
                   rr_iq_real_frame_t *q_view) {
   if (!input || !input->samples || !i || !q || !i_view || !q_view ||
       !input->frames || input->frames > capacity ||
       !rr_iq_stream_valid(&input->stream) || input->stream.channels != 1 ||
       input->first_sample > UINT64_MAX - input->frames) return 0;
   const uint8_t *raw = input->samples;
   for (size_t n = 0; n < input->frames; ++n) {
      float re, im;
      if (input->stream.format == RR_IQ_CU8) {
         re = ((float)raw[n*2] - 127.5f) / 128.f;
         im = ((float)raw[n*2+1] - 127.5f) / 128.f;
      } else if (input->stream.format == RR_IQ_CS16) {
         size_t pos = n*4;
         re = (float)(int16_t)((uint16_t)raw[pos] | (uint16_t)raw[pos+1] << 8) / 32768.f;
         im = (float)(int16_t)((uint16_t)raw[pos+2] | (uint16_t)raw[pos+3] << 8) / 32768.f;
      } else {
         size_t pos = n*8;
         uint32_t a = (uint32_t)raw[pos] | (uint32_t)raw[pos+1] << 8 |
                      (uint32_t)raw[pos+2] << 16 | (uint32_t)raw[pos+3] << 24;
         uint32_t b = (uint32_t)raw[pos+4] | (uint32_t)raw[pos+5] << 8 |
                      (uint32_t)raw[pos+6] << 16 | (uint32_t)raw[pos+7] << 24;
         memcpy(&re, &a, sizeof(re));
         memcpy(&im, &b, sizeof(im));
         if (!isfinite(re) || !isfinite(im)) return 0;
      }
      i[n] = re;
      q[n] = im;
   }
   rr_iq_real_frame_t view = {
      .frames = input->frames,
      .sample_rate_hz = input->stream.sample_rate_hz,
      .center_hz = input->stream.center_hz,
      .first_sample = input->first_sample,
      .discontinuity = input->discontinuity
   };
   *i_view = view;
   i_view->samples = i;
   *q_view = view;
   q_view->samples = q;
   return input->frames;
}

size_t rr_iq_combine(const rr_iq_real_frame_t *i, const rr_iq_real_frame_t *q,
                     int16_t *interleaved, size_t capacity,
                     rr_iq_buffer_t *result) {
   if (!i || !q || !i->samples || !q->samples || !interleaved || !result ||
       !i->frames || i->frames > capacity ||
       i->frames != q->frames || i->sample_rate_hz != q->sample_rate_hz ||
       !i->sample_rate_hz || i->center_hz != q->center_hz ||
       i->first_sample != q->first_sample ||
       i->first_sample > UINT64_MAX - i->frames ||
       i->discontinuity != q->discontinuity) return 0;
   for (size_t n = 0; n < i->frames; ++n) {
      if (!isfinite(i->samples[n]) || !isfinite(q->samples[n])) return 0;
      const float re = fmaxf(-1.f,fminf(1.f,i->samples[n]));
      const float im = fmaxf(-1.f,fminf(1.f,q->samples[n]));
      interleaved[n*2] = (int16_t)lrintf(re * 32767.f);
      interleaved[n*2+1] = (int16_t)lrintf(im * 32767.f);
   }
   *result = (rr_iq_buffer_t){
      .samples = interleaved, .frames = i->frames,
      .first_sample = i->first_sample, .discontinuity = i->discontinuity,
      .stream = {
         .sample_rate_hz = i->sample_rate_hz, .center_hz = i->center_hz,
         .bandwidth_hz = i->sample_rate_hz,
         .format = RR_IQ_CS16, .channels = 1
      }
   };
   return i->frames;
}
