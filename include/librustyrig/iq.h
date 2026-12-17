//      This is part of rustyrig-fw. https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
/* Experimental RustyRig SDR utility descriptors. Not yet public ABI; do not serialize these native structs over a network. */
#ifndef RRSDRUTILS_H
#define RRSDRUTILS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum rr_iq_format {
   RR_IQ_CU8 = 1,  /* interleaved unsigned I/Q, offset 128 */
   RR_IQ_CS16 = 2, /* interleaved signed I/Q */
   RR_IQ_CF32 = 3  /* interleaved float I/Q */
} rr_iq_format_t;

typedef struct rr_iq_stream_desc {
   uint32_t sample_rate_hz;
   uint64_t center_hz;
   uint32_t bandwidth_hz;
   rr_iq_format_t format;
   uint32_t channels;
} rr_iq_stream_desc_t;

typedef struct rr_iq_buffer {
   const void *samples;
   size_t frames;
   rr_iq_stream_desc_t stream;
   uint64_t first_sample; /* position in the producer's sample clock */
   bool discontinuity;
} rr_iq_buffer_t;

typedef struct rr_slice_request {
   uint64_t center_hz;
   uint32_t bandwidth_hz;
   uint32_t output_rate_hz;
   rr_iq_format_t output_format;
} rr_slice_request_t;

/* Lossless RF/IQ slice transport metadata. All fields are logical values, NOT a serialized wire struct; encode explicitly with fixed endianness. If compression
 * is ineffective, send the exact raw bytes instead. */
typedef enum rr_iq_lossless_codec {
   RR_IQ_CODEC_RAW = 0,
   RR_IQ_CODEC_LZ4 = 1,
   RR_IQ_CODEC_ZSTD = 2,
   RR_IQ_CODEC_DELTA_ZSTD = 3 /* reversible integer delta + zstd; CS16 only */
} rr_iq_lossless_codec_t;

typedef struct rr_iq_chunk_desc {
   uint64_t sequence;
   uint64_t first_sample;
   uint32_t frames;
   uint32_t raw_bytes;
   uint32_t encoded_bytes;
   rr_iq_lossless_codec_t codec;
   bool discontinuity; /* reset predictive state; never silently conceal dropped samples */
} rr_iq_chunk_desc_t;

#define RR_IQ_MAX_CHUNK_BYTES (4u * 1024u * 1024u)
size_t rr_iq_bytes_per_frame(const rr_iq_stream_desc_t *stream);
bool rr_iq_chunk_valid(const rr_iq_stream_desc_t *stream, const rr_iq_chunk_desc_t *chunk);

/* Native-rate complex stream adapters for graph IQ Splitter/Combiner.
 * REAL means synchronous float samples, never scalar CV or PCM speaker
 * channels. Both components retain RF center and the producer's sample clock.
 * Caller owns buffers and must handle discontinuity/reset at stream changes. */
typedef struct rr_iq_real_frame {
   const float *samples;
   size_t frames;
   uint32_t sample_rate_hz;
   uint64_t center_hz, first_sample;
   bool discontinuity;
} rr_iq_real_frame_t;

/* Split frame->samples into two float arrays, each with 'capacity' entries.
 * Outputs may be wired independently; they have identical clock metadata.
 * Returns 0 on malformed input, incompatible format or insufficient storage. */
size_t rr_iq_split(const rr_iq_buffer_t *input, float *i, float *q,
                   size_t capacity, rr_iq_real_frame_t *i_view,
                   rr_iq_real_frame_t *q_view);
/* Merge two clock-aligned REAL streams to interleaved signed 16-bit I/Q.
 * Rejected if either RF center, sample rate, sample position or count differs.
 * This does not resample, decode or modify the physical RF tuning. */
size_t rr_iq_combine(const rr_iq_real_frame_t *i, const rr_iq_real_frame_t *q,
                     int16_t *interleaved, size_t capacity,
                     rr_iq_buffer_t *result);

/* First, conservative validation helpers. DSP execution is not implemented. */
bool rr_iq_stream_valid(const rr_iq_stream_desc_t *stream);
/* A slice has a tunable digital center inside a fixed parent capture. This operation must never retune the physical SDR/LO. */
bool rr_slice_can_tune(const rr_iq_stream_desc_t *parent_capture, const rr_slice_request_t *slice, uint64_t target_center_hz);
bool rr_slice_fits(const rr_iq_stream_desc_t *source, const rr_slice_request_t *slice);

#endif
