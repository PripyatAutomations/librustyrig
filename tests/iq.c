// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
#include <librustyrig/iq.h>
#include <assert.h>

int main(void) {
   rr_iq_stream_desc_t source = {.sample_rate_hz = 2400000, .center_hz = 145000000, .bandwidth_hz = 2000000, .format = RR_IQ_CS16, .channels = 1};
   rr_slice_request_t slice = {.center_hz = 145100000, .bandwidth_hz = 3000, .output_rate_hz = 12000, .output_format = RR_IQ_CF32};
   assert(rr_iq_stream_valid(&source));
   assert(rr_slice_fits(&source, &slice));
   /* A derived VFO may tune digitally, never retuning the parent LO. */
   assert(rr_slice_can_tune(&source, &slice, 144500000));
   assert(rr_slice_can_tune(&source, &slice, 145998000));
   assert(!rr_slice_can_tune(&source, &slice, 146100000));
   slice.center_hz = 147000000;
   assert(!rr_slice_fits(&source, &slice));
   slice.center_hz = 145100000;
   slice.output_rate_hz = 2000;
   assert(!rr_slice_fits(&source, &slice));

   rr_iq_chunk_desc_t chunk = {.sequence = 0, .first_sample = 1000, .frames = 320, .raw_bytes = 320 * 4, .encoded_bytes = 320 * 4, .codec = RR_IQ_CODEC_RAW};
   source.channels = 1;
   assert(rr_iq_bytes_per_frame(&source) == 4); /* complex int16 I + Q */
   assert(rr_iq_chunk_valid(&source, &chunk));
   chunk.codec = RR_IQ_CODEC_DELTA_ZSTD;
   chunk.encoded_bytes = 460;
   assert(rr_iq_chunk_valid(&source, &chunk));
   source.format = RR_IQ_CF32;
   assert(!rr_iq_chunk_valid(&source, &chunk));
   source.format = RR_IQ_CS16;
   chunk.raw_bytes--;
   assert(!rr_iq_chunk_valid(&source, &chunk));
   chunk.raw_bytes++;
   chunk.codec = RR_IQ_CODEC_RAW;
   assert(!rr_iq_chunk_valid(&source, &chunk)); /* cannot rename compressed as raw */
   chunk.encoded_bytes = chunk.raw_bytes;
   chunk.frames = UINT32_MAX;
   assert(!rr_iq_chunk_valid(&source, &chunk));

   /* The native complex stream clock survives splitting and recombination.
    * I and Q are sample streams, not two 16 kHz speaker channels. */
   const int16_t samples[]={16384,-8192,-16384,8192,4000,-1000};
   rr_iq_buffer_t src={
      .samples=samples,.frames=3,.first_sample=42,.discontinuity=true,
      .stream={.sample_rate_hz=384000,.center_hz=7100000,
               .bandwidth_hz=384000,.format=RR_IQ_CS16,.channels=1}
   };
   float i[3]={0},q[3]={0};
   rr_iq_real_frame_t iv={0},qv={0};
   assert(rr_iq_split(&src,i,q,3,&iv,&qv)==3);
   assert(iv.sample_rate_hz==384000 && qv.sample_rate_hz==384000);
   assert(iv.first_sample==42 && iv.center_hz==7100000 && iv.discontinuity);
   assert(i[0]>.49f && i[0]<.51f && q[0]<-.24f && q[0]>-.26f);
   int16_t merged[6]={0};
   rr_iq_buffer_t out={0};
   assert(rr_iq_combine(&iv,&qv,merged,3,&out)==3);
   assert(out.stream.sample_rate_hz==384000 && out.stream.format==RR_IQ_CS16);
   assert(out.first_sample==42 && out.discontinuity);
   assert(merged[0]==16384 || merged[0]==16383);
   qv.center_hz++;
   assert(!rr_iq_combine(&iv,&qv,merged,3,&out));
   qv.center_hz--;
   qv.sample_rate_hz=48000;
   assert(!rr_iq_combine(&iv,&qv,merged,3,&out));
   qv.sample_rate_hz=384000;
   qv.first_sample++;
   assert(!rr_iq_combine(&iv,&qv,merged,3,&out));
   return 0;
}
