/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LIBRUSTYRIG_TCI_IQ_H
#define LIBRUSTYRIG_TCI_IQ_H
#include <librustyrig/tci.h>
#include <librustyrig/iq.h>
/* Adapt one already-validated TCI I/Q message to the graph's native complex
 * buffer. Source samples are I,Q interleaved (two scalar channels). Caller
 * owns scratch and the returned view borrows it. No audio or PT T routes,
 * retuning, resampling, or waterfall FFT occurs here. */
/* Normalize an already-validated TCI PCM/IQ sample payload to F32LE
 * scalar channels. The caller supplies at least payload_samples floats.
 * No implicit channel mixing, resampling or TX activation. */
size_t rr_tci_samples_to_float(const rr_tci_stream_t *stream,
                               float *scratch,size_t scalar_capacity);
size_t rr_tci_iq_to_graph(const rr_tci_stream_t *stream,
                          uint64_t center_hz,uint64_t first_sample,
                          float *scratch,size_t complex_capacity,
                          rr_iq_buffer_t *view);
#endif
