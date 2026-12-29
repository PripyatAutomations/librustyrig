// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_FWDSP_CHILD_PROTOCOL_H
#define RR_FWDSP_CHILD_PROTOCOL_H
/* Stable fixed-size local child/manager IPC framing, usable without
 * supervisor internals, radio connections, GTK or GStreamer. */
#include <stdint.h>
// Local child IPC: high length bit marks codec/container initialization data.
#define FWDSP_FRAME_STREAM_HEADER 0x80000000U

#define FWDSP_CTRL_MAGIC 0x46574453U
#define FWDSP_CTRL_SET_VOLUME 1           // set volume
#define FWDSP_CTRL_SHUTDOWN 2             // shut down process
#define FWDSP_CTRL_CONFIGURE 3            // Configure the pipeline
#define FWDSP_CTRL_PAUSE 4                // Pause the stream
#define FWDSP_CTRL_RESUME 5               // Resume the stream
#define FWDSP_CTRL_FLUSH 6                // Flush the buffer
#define FWDSP_CTRL_START_RECORD 7         // Start recording the raw audio
#define FWDSP_CTRL_SET_QUALITY 9          // normalized encoder quality hint, 25..100
#define FWDSP_CTRL_SET_PROPERTY 10        /* processor element control, finite numeric value */
#define FWDSP_CTRL_SET_PROPERTY_STRING 11 /* bounded string GObject property */
#define FWDSP_CTRL_LV2_CV 12             /* native LV2 CVPort constant value */
#define FWDSP_CTRL_LV2_MIDI 13           /* native LV2 short MIDI event (1-3 bytes) */
#define FWDSP_CTRL_STOP_RECORD 8          // Stop recording the raw audio
#define FWDSP_RECORD_USER_LEN 64
#define FWDSP_RECORD_ID_LEN 64
#define FWDSP_RECORD_FILE_LEN 512

struct fwdsp_control_msg {
   uint32_t magic;
   uint8_t type;
   uint8_t value;
   uint16_t reserved;
   // START_RECORD only: direction + 1 (0 means unspecified), and identity.
   // Local manager/child IPC; rebuild fwdsp and libfwdspmgr together.
   uint8_t record_direction;
   char record_user[FWDSP_RECORD_USER_LEN];
   char record_id[FWDSP_RECORD_ID_LEN];
   /* SET_PROPERTY reuses record_user for element, record_id for property, and the first sizeof(double) bytes of record_file for a finite value. Do not change
    * the packet size: deployed workers consume this fixed framing for volume, recording and quality control messages too. */
   char record_file[FWDSP_RECORD_FILE_LEN];
};

#endif
