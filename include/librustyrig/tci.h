/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RUSTYRIG_TCI_H
#define RUSTYRIG_TCI_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* Expert Electronics TCI: pure wire codec, no network or rig side effects. */
#define RR_TCI_HEADER_SIZE 64u
#define RR_TCI_MAX_SAMPLES 16384u
#define RR_TCI_MAX_TEXT 4096u
#define RR_TCI_MAX_ARGS 12u
typedef enum {
   RR_TCI_IQ_STREAM=0,RR_TCI_RX_AUDIO_STREAM=1,
   RR_TCI_TX_AUDIO_STREAM=2,RR_TCI_TX_CHRONO=3,
   RR_TCI_LINEOUT_STREAM=4
} rr_tci_stream_type_t;
typedef enum {
   RR_TCI_INT16=0,RR_TCI_INT24=1,RR_TCI_INT32=2,RR_TCI_FLOAT32=3
} rr_tci_sample_format_t;
typedef struct {
   unsigned receiver,sample_rate,format,codec,crc,length,type,channels;
   unsigned payload_samples;
   const uint8_t *payload; /* Borrowed from incoming websocket message. */
   size_t payload_size;
   bool length_is_frames; /* Compatibility with per-channel length senders. */
} rr_tci_stream_t;
typedef struct {
   char name[48];
   unsigned argc;
   char args[RR_TCI_MAX_ARGS][128];
} rr_tci_command_t;
unsigned rr_tci_sample_bytes(unsigned format);
bool rr_tci_command_parse(const char *text,size_t size,rr_tci_command_t *out);
size_t rr_tci_command_format(const rr_tci_command_t *cmd,char *out,size_t cap);
bool rr_tci_stream_parse(const void *data,size_t size,rr_tci_stream_t *out);
bool rr_tci_stream_header(const rr_tci_stream_t *in,uint8_t header[RR_TCI_HEADER_SIZE]);
/* Serialize one graph-provided interleaved F32 PCM batch as TCI TX audio.
 * The rig worker must independently verify authorization, PTT, and a
 * connected TX graph cable before invoking this pure format converter.
 * Returns packet bytes (header + little-endian S16 payload), or 0. */
size_t rr_tci_tx_audio_packet(unsigned receiver,unsigned sample_rate,
                             unsigned channels,const float *samples,
                             size_t frames,uint8_t *packet,size_t capacity);
#endif
